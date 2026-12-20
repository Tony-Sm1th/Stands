#include "ElecADA.h"

/* ========================================================================== */
/*                       ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ И БУФЕРЫ                       */
/* ========================================================================== */
extern float CAPACITOR;
extern float INTEGRATOR_ADC_VOLT;
extern float INTEGRATOR_COMP_VOLT;
extern DMA_HandleTypeDef hdma_usart3_tx;

DOSIMETER_MODE dosimeter_mode = SETTINGS_MODE;
uint16_t MAX_ADC = ADC_DEFAULT_MAX_CODE;
ADC_STATE adc_state = RESET_ADC;
Timers_t tim = {0};

Testing_t ts = {
	.adc_period_us = 0,
	.time_update = DEFAULT_TIME_UPDATE_MS,
	.win_n = DEFAULT_WIN_SIZE,
	.rst_mode = 0,
	.ch_mode = 1,
	.first_entry = true,
	.start = false};

static char buf[UART_TX_BUF_SIZE] = {0};
static int64_t test_arr[TEST_ARR_MAX_LEN] = {0};
static int k = 0;

/* Буфер скользящего окна для предиктивного сброса по АЦП */
static int32_t win_buf[MAX_WIN_SIZE] = {0};
static uint8_t win_idx = 0;
static uint8_t win_count = 0;
static int64_t win_sum = 0;

/* ========================================================================== */
/*             БУФЕРЫ И ТАБЛИЦЫ ФАЗОВОЙ КОМПЕНСАЦИИ СЕТИ 50 Гц                */
/* ========================================================================== */
#define MAINS_PERIOD_TICKS (MAINS_PERIOD_US * TO_US) // 20000 мкс * 216 = 4 320 000 тактов ядра

static uint32_t phase_last_cyccnt = 0; // Последнее считанное значение DWT->CYCCNT
static uint32_t phase_acc_ticks = 0;   // Текущая фаза сети в тактах ядра [0 .. MAINS_PERIOD_TICKS - 1]
static bool phase_inited = false;

static float mains_rate_table[MAINS_BINS] = {0.0f}; // Скорость помехи (отсчёты АЦП / мкс) по фазам
static double cal_sum_rate[MAINS_BINS] = {0.0};		// Накопитель скорости при калибровке
static uint16_t cal_hits[MAINS_BINS] = {0};			// Число попаданий в каждый фазовый бин
static uint8_t cal_current_period = 0;				// Текущий номер периода 20 мс при калибровке

/* ========================================================================== */
/*             СЛОЙ 1: УПРАВЛЕНИЕ АППАРАТУРОЙ (КЛЮЧИ, АЦП, КОМПАРАТОР)       */
/* ========================================================================== */

static inline void Set_Mux_Channel(uint8_t ch)
{
	HAL_GPIO_WritePin(MUX_CH_GPIO_Port, MUX_CH_Pin, (ch == 0) ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

void Set_Channel_State(uint8_t ch, ADC_STATE state)
{
	GPIO_TypeDef *in_port = (ch == 0) ? MCU1_S2_GPIO_Port : MCU2_S1_GPIO_Port;
	uint16_t in_pin = (ch == 0) ? MCU1_S2_Pin : MCU2_S1_Pin;
	GPIO_TypeDef *rst_port = (ch == 0) ? MCU1_S1_GPIO_Port : MCU2_S2_GPIO_Port;
	uint16_t rst_pin = (ch == 0) ? MCU1_S1_Pin : MCU2_S2_Pin;

	/* Единая полярность для обоих каналов: 0 (RESET) = замкнут, 1 (SET) = разомкнут */
	switch (state)
	{
	case HOLD_ADC:
	case PRE_INT_HOLD_ADC:
		HAL_GPIO_WritePin(in_port, in_pin, GPIO_PIN_SET);	// Входной S1 разомкнут
		HAL_GPIO_WritePin(rst_port, rst_pin, GPIO_PIN_SET); // Сброс S2 разомкнут
		break;

	case RESET_ADC:
		HAL_GPIO_WritePin(in_port, in_pin, GPIO_PIN_SET);	  // Входной S1 разомкнут
		HAL_GPIO_WritePin(rst_port, rst_pin, GPIO_PIN_RESET); // Сброс S2 замкнут (разряд)
		break;

	case START_INTEGRATING:
		HAL_GPIO_WritePin(in_port, in_pin, GPIO_PIN_RESET); // Входной S1 замкнут (ток в конденсатор)
		HAL_GPIO_WritePin(rst_port, rst_pin, GPIO_PIN_SET); // Сброс S2 разомкнут
		break;

	case CLOSE_BOTH:
		HAL_GPIO_WritePin(in_port, in_pin, GPIO_PIN_RESET);
		HAL_GPIO_WritePin(rst_port, rst_pin, GPIO_PIN_RESET);
		break;

	default:
		HAL_GPIO_WritePin(in_port, in_pin, GPIO_PIN_SET);
		HAL_GPIO_WritePin(rst_port, rst_pin, GPIO_PIN_SET);
		break;
	}
}

void Set_ADC_switches(ADC_STATE state)
{
	Set_Channel_State(0, state);
}

/*
 * Запуск таймера преобразования АЦП (TIM2, тактирование APB1 = 108 МГц).
 * Режим зависит от этапа измерения и настройки ts.adc_period_us:
 *  - Одиночный импульс (OPM = 1, ARR = 2 -> цикл 3 мкс): используется при замере пьедестала
 *    (ts.is_pre_int_measure == true) или в максимально быстром режиме (ts.adc_period_us == 0).
 *  - Непрерывный PWM (OPM = 0, ARR = adc_period_us - 1): используется на рабочей пиле при
 *    adc_period_us >= 6 мкс для жёсткой аппаратной сетки отсчётов без программного джиттера.
 */
void Start_ADC(void)
{
	HAL_GPIO_WritePin(L_ERROR_GPIO_Port, L_ERROR_Pin, SET);

	// 1. Останавливаем счётчик TIM2 на время реконфигурации регистров
	adc_tim->CR1 &= ~TIM_CR1_CEN;

	// 2. Гарантируем предделитель 107 (108 МГц / (107 + 1) = 1 МГц -> 1 тик = 1 мкс)
	//    и длительность низкого уровня импульса CNV = 1 мкс (CCR1 = 1 в режиме PWM2)
	adc_tim->PSC = ADC_TIM_PSC_1MHZ;
	adc_tim->CCR1 = ADC_CNV_PULSE_US;

	// 3. Выбираем режим: одиночный такт (OPM) или непрерывный аппаратный PWM
	if (ts.is_pre_int_measure || ts.adc_period_us < ADC_MIN_PERIOD_US)
	{
		adc_tim->CR1 |= TIM_CR1_OPM;	   // One-Pulse Mode: таймер сам остановится по достижении ARR
		adc_tim->ARR = ADC_FAST_CYCLE_ARR; // Период 3 мкс: 1 мкс на импульс CNV + 2 мкс на конверсию AD7685
	}
	else
	{
		adc_tim->CR1 &= ~TIM_CR1_OPM;		  // Непрерывный режим (Repetitive PWM): строгий аппаратный период
		adc_tim->ARR = ts.adc_period_us - 1U; // Например, для 30 мкс записываем 29 (счёт 0..29)
	}

	// 4. Принудительно генерируем событие обновления (UG = 1), чтобы загрузить PSC, ARR и CCR1
	//    из теневых регистров в активные до старта, затем сразу сбрасываем флаг UIF
	adc_tim->EGR = TIM_EGR_UG;
	adc_tim->SR = ~TIM_SR_UIF;
	adc_tim->CNT = 0U;

	// 5. Разрешаем выход канала CH1 (вывод CNV на АЦП) и прерывание по переполнению (UIE)
	adc_tim->CCER |= TIM_CCER_CC1E;
	adc_tim->DIER |= TIM_DIER_UIE;

	// 6. Запускаем таймер (CEN = 1)
	adc_tim->CR1 |= TIM_CR1_CEN;
}

void Stop_ADC(void)
{
	// Запрещаем прерывание по обновлению (UIE) и останавливаем счётчик (CEN = 0)
	adc_tim->DIER &= ~TIM_DIER_UIE;
	adc_tim->CR1 &= ~TIM_CR1_CEN;
	adc_tim->SR = ~TIM_SR_UIF;
}

// Безопасно глушит активный такт таймера АЦП, исключая наложение прерывания на SPI1
void Abort_ADC_Cycle(void)
{
	adc_tim->CR1 &= ~TIM_CR1_CEN;	// Мгновенно останавливаем счётчик TIM2
	adc_tim->DIER &= ~TIM_DIER_UIE; // Запрещаем генерацию прерывания TIM2_IRQn
	adc_tim->SR = ~TIM_SR_UIF;		// Сбрасываем возможный отложенный флаг обновления
	ts.adc_ready = false;
}

/*
 * Синхронный одиночный замер АЦП (для пьедесталов, пиков пилы и точки B в SYNC_MODE).
 * Всегда выполняется в режиме One-Pulse Mode за фиксированные 3 мкс с отключением IRQ на время SPI.
 */
uint16_t Measure_ADC_Immediate(void)
{
	uint16_t val = 0;
	Abort_ADC_Cycle();

	adc_tim->PSC = ADC_TIM_PSC_1MHZ;
	adc_tim->CCR1 = ADC_CNV_PULSE_US;
	adc_tim->ARR = ADC_FAST_CYCLE_ARR; // Цикл 3 мкс (CNV + конверсия AD7685)
	adc_tim->CR1 |= TIM_CR1_OPM;	   // Одиночный проход до ARR с автоостановкой
	adc_tim->EGR = TIM_EGR_UG;		   // Загружаем регистры
	adc_tim->SR = ~TIM_SR_UIF;		   // Чистим флаг UIF после UG
	adc_tim->CNT = 0U;
	adc_tim->CCER |= TIM_CCER_CC1E; // Включаем выход CNV
	adc_tim->CR1 |= TIM_CR1_CEN;	// Запускаем одиночный такт

	// Ждём аппаратного завершения конверсии АЦП по флагу UIF (ровно 3 мкс)
	while ((adc_tim->SR & TIM_SR_UIF) == 0U)
	{
		__NOP();
	}
	adc_tim->SR = ~TIM_SR_UIF;

	__disable_irq();
	HAL_SPI_Receive(&adc_spi, (uint8_t *)&val, 1, ADC_SPI_TIMEOUT_MS);
	__enable_irq();
	return val;
}

void Start_Comparator(void)
{
	// Гарантируем, что сам аппаратный счётчик TIM5 запущен в фоне
	__HAL_TIM_ENABLE(&pulse_cnt);

	if (ts.rst_mode == 1)
	{
		// В режиме отсечки по АЦП полностью запрещаем прерывания от TIM5 в NVIC
		Stop_Comparator();
		return;
	}

	// В режиме отсечки по компаратору (rst_mode == 0) очищаем флаги и включаем прерывание
	__HAL_TIM_CLEAR_FLAG(&pulse_cnt, TIM_FLAG_TRIGGER | TIM_FLAG_UPDATE);
	HAL_NVIC_ClearPendingIRQ(pulse_timer_IRQ);
	__HAL_TIM_ENABLE_IT(&pulse_cnt, TIM_IT_TRIGGER);
	HAL_NVIC_EnableIRQ(pulse_timer_IRQ);
}

void Stop_Comparator(void)
{
	// Запрещаем прерывания в периферии таймера и на уровне контроллера NVIC
	__HAL_TIM_DISABLE_IT(&pulse_cnt, TIM_IT_TRIGGER | TIM_IT_UPDATE);
	HAL_NVIC_DisableIRQ(pulse_timer_IRQ);
	__HAL_TIM_CLEAR_FLAG(&pulse_cnt, TIM_FLAG_TRIGGER | TIM_FLAG_UPDATE);
	HAL_NVIC_ClearPendingIRQ(pulse_timer_IRQ);
	// Важно: __HAL_TIM_DISABLE(&pulse_cnt) НЕ вызываем, чтобы TIM5->CNT продолжал считать импульсы в фоне!
}

/* ========================================================================== */
/*                 СЛОЙ 2: УПРАВЛЕНИЕ ЦИКЛОМ ИНТЕГРИРОВАНИЯ                   */
/* ========================================================================== */

void Start_Integrator_Processing(void)
{
	ts.active_ch = 0;

	if (ts.ch_mode == 2)
	{
		/* --- РЕЖИМ 2 КАНАЛА ("ПИНГ-ПОНГ") --- */
		// 1. Разряжаем оба канала одновременно (4 мкс)
		Set_Channel_State(0, RESET_ADC);
		Set_Channel_State(1, RESET_ADC);
		delay_us(INT_RESET_TIME_US);
		// 2. Переводим оба в Pre-Int Hold (2 мкс)
		Set_Channel_State(0, PRE_INT_HOLD_ADC);
		Set_Channel_State(1, PRE_INT_HOLD_ADC);
		delay_us(INT_PRE_HOLD_TIME_US);
		// 3. Предварительно замеряем стартовую "полку" Канала 2 (пока пучка ещё нет)
		Set_Mux_Channel(1);
		delay_us(MUX_SWITCH_SETTLE_US);
		ts.ch_base[1] = Measure_ADC_Immediate();

		// 4. Возвращаем DG419DJ на Канал 1 и запускаем штатный замер Точки (A) в while(1)
		Set_Mux_Channel(0);
		ts.is_pre_int_measure = true;
		Start_ADC();
	}
	else
	{
		/* --- РЕЖИМ 1 КАНАЛ --- */
		Set_Mux_Channel(0);
		Set_Channel_State(1, RESET_ADC); // Второй канал заперт в разряде

		Set_Channel_State(0, RESET_ADC);
		delay_us(INT_RESET_TIME_US);
		Set_Channel_State(0, PRE_INT_HOLD_ADC);
		delay_us(INT_PRE_HOLD_TIME_US);

		ts.is_pre_int_measure = true;
		Start_ADC();
	}
}

void Stop_Integrator_Processing(void)
{
	Stop_Comparator();
	Set_ADC_switches(HOLD_ADC);
	Start_ADC();
	delay_us(INT_STOP_HOLD_US);
	Set_ADC_switches(RESET_ADC);
}

void Reset_Integrator(void)
{
	Stop_Comparator();
	Set_Mux_Channel(0);
	Set_Channel_State(0, RESET_ADC);
	Set_Channel_State(1, RESET_ADC);
	ts.active_ch = 0;
}

uint16_t Restart_Ramp_Cycle(bool measure_peak)
{
	uint16_t peak_adc = 0;

	if (ts.ch_mode == 2)
	{
		/* --- ЭСТАФЕТА БЕЗ ПОТЕРИ ЗАРЯДА ("ПИНГ-ПОНГ") --- */
		uint8_t old_ch = ts.active_ch;
		uint8_t new_ch = old_ch ^ 1; // 0 <-> 1
									 // 1. Make-Before-Break: сначала подключаем новый канал к току, затем замораживаем старый в HOLD
		Set_Channel_State(new_ch, START_INTEGRATING);
		ts.last_sample_cyc = DWT->CYCCNT; // Фиксируем точный старт интегрирования нового канала!
		__NOP();
		__NOP();
		__NOP();
		Set_Channel_State(old_ch, HOLD_ADC);

		// 2. Пока DG419DJ ещё смотрит на замороженный old_ch, считываем его пик
		if (measure_peak)
		{
			delay_us(INT_PEAK_SETTLE_US);
			peak_adc = Measure_ADC_Immediate();
		}

		// 3. Перебрасываем DG419DJ на новый активный канал
		Set_Mux_Channel(new_ch);
		ts.active_ch = new_ch;
		ts.last_adc = ts.ch_base[new_ch];

		// 4. В фоне разряжаем отработавший old_ch и ставим в PRE_INT_HOLD ждать следующей очереди
		Set_Channel_State(old_ch, RESET_ADC);
		delay_us(INT_RESET_TIME_US);
		Set_Channel_State(old_ch, PRE_INT_HOLD_ADC);
		return peak_adc;
	}
	else
	{
		/* --- РЕЖИМ 1 КАНАЛ --- */
		if (measure_peak)
		{
			Set_Channel_State(0, HOLD_ADC);
			delay_us(INT_PEAK_SETTLE_US);
			peak_adc = Measure_ADC_Immediate();
		}
		Set_Channel_State(0, RESET_ADC);
		delay_us(INT_RESET_TIME_US);
		Set_Channel_State(0, PRE_INT_HOLD_ADC);
		delay_us(INT_PRE_HOLD_TIME_US);
		ts.last_adc = Measure_ADC_Immediate();
		ts.last_sample_cyc = DWT->CYCCNT; // Обновляем метку времени начала новой пилы
		return peak_adc;
	}
}
/* ========================================================================== /
/             СЛОЙ 3: ФАЗА СЕТИ 50 Гц, СКОЛЬЗЯЩЕЕ ОКНО И МАТЕМАТИКА          /
/ ========================================================================== */
/*
• Фоновое обновление непрерывного фазового аккумулятора сети 50 Гц (0..19999 мкс)
• на базе аппаратного 32-битного счётчика тактов ядра DWT->CYCCNT (216 МГц).
• Вызывается в главном цикле while(1) и при каждом отсчёте АЦП, чтобы избежать
• переполнения 32-битной разности тактов (раз в ~19.88 секунд) в паузах между спотами.
*/
void Update_50Hz_Phase_Background(void)
{
	uint32_t now = DWT->CYCCNT;
	if (!phase_inited)
	{
		phase_last_cyccnt = now;
		phase_acc_ticks = 0;
		phase_inited = true;
		return;
	}
	uint32_t diff = now - phase_last_cyccnt; // Беззнаковая арифметика корректно обрабатывает переполнение 2^32
	phase_last_cyccnt = now;
	phase_acc_ticks = (phase_acc_ticks + diff) % MAINS_PERIOD_TICKS; 
	//MAINS_PERIOD_TICKS длительность одного полного периода синусоиды 50 Гц в тактах процессора
}
/* Возвращает текущую фазу сети 50 Гц в микросекундах [0 .. 19999] */
static inline uint32_t Get_50Hz_Phase_Us(void)
{
	Update_50Hz_Phase_Background();
	return phase_acc_ticks / TO_US;
}
/*
• Линейная интерполяция скорости сетевой помехи (отсчёты АЦП / мкс)
• из накопленной 1000-точечной таблицы для произвольной фазы phase_us [0..19999].
*/
static float Get_Interpolated_Mains_Rate(uint32_t phase_us)
{
	uint32_t idx0 = (phase_us / MAINS_BIN_US) % MAINS_BINS;
	uint32_t idx1 = (idx0 + 1U) % MAINS_BINS;
	float frac = (float)(phase_us % MAINS_BIN_US) / (float)MAINS_BIN_US;
	return mains_rate_table[idx0] * (1.0f - frac) + mains_rate_table[idx1] * frac;
}
/*
• Завершение калибровки 50 Гц: усреднение накопленных данных по каждому бину,
• заполнение возможных пустых ячеек (если adc_period_us > 20 мкс) линейной
• интерполяцией и автоматический возврат в исходный режим (SETTINGS или SYNC).
*/
static void Finish_50Hz_Calibration(void)
{
	// 1. Вычисляем среднюю скорость наводки (отсчётов/мкс) для всех бинов, куда попали замеры
	int first_valid = -1;
	for (uint32_t i = 0; i < MAINS_BINS; i++)
	{
		if (cal_hits[i] > 0)
		{
			mains_rate_table[i] = (float)(cal_sum_rate[i] / (double)cal_hits[i]);
			if (first_valid < 0)
			{
				first_valid = (int)i;
			}
		}
		else
		{
			mains_rate_table[i] = 0.0f;
		}
	}

	// 2. Если были пропущенные бины (например, при шаге АЦП 30 мкс > ширины бина 20 мкс),
	//    заполняем их линейной интерполяцией по кругу (с учётом цикличности 0..999)
	if (first_valid >= 0)
	{
		uint32_t prev = (uint32_t)first_valid;
		uint32_t curr = (prev + 1U) % MAINS_BINS;
		uint32_t visited = 0;
		while (visited < MAINS_BINS)
		{
			if (cal_hits[curr] > 0)
			{
				uint32_t gap = (curr >= prev) ? (curr - prev) : (MAINS_BINS - prev + curr);
				if (gap > 1U)
				{
					float v0 = mains_rate_table[prev];
					float v1 = mains_rate_table[curr];
					for (uint32_t step = 1U; step < gap; step++)
					{
						uint32_t fill_idx = (prev + step) % MAINS_BINS;
						float alpha = (float)step / (float)gap;
						mains_rate_table[fill_idx] = v0 * (1.0f - alpha) + v1 * alpha;
					}
				}
				prev = curr;
			}
			curr = (curr + 1U) % MAINS_BINS;
			visited++;
		}
	}

	// 3. Считаем размах (peak-to-peak) наводки за 20 мс в отсчётах АЦП для информативного вывода
	float min_v = 0.0f, max_v = 0.0f, integral_v = 0.0f;
	for (uint32_t i = 0; i < MAINS_BINS; i++)
	{
		integral_v += mains_rate_table[i] * (float)MAINS_BIN_US;
		if (i == 0 || integral_v < min_v)
			min_v = integral_v;
		if (i == 0 || integral_v > max_v)
			max_v = integral_v;
	}

	ts.cal_50hz_active = false;
	ts.comp_50hz_enabled = true;

	// 4. Останавливаем калибровочный прогон и восстанавливаем исходные режимы (ch_mode и mode)
	Stop_Comparator();
	Abort_ADC_Cycle();
	Stop_ADC();
	Reset_Integrator();
	Reset_Moving_Window();

	ts.adc_dose = 0;
	ts.pulse_dose = 0;
	ts.pulses = 0;
	ts.last_adc = 0;
	__HAL_TIM_SET_COUNTER(&pulse_cnt, 0);

	ts.ch_mode = (ts.cal_saved_ch_mode == 2U) ? 2U : 1U;
	ts.mode = ts.cal_saved_mode;
	dose_parse_data(&(ts.mode));

	if (ts.mode == 1)
	{
		// Возврат в режим SYNC_MODE (ожидание внешнего синхроимпульса)
		ts.start = ts.cal_was_running;
		ts.sync_window_active = false;
		ts.stop_sync = false;
		if (ts.start)
		{
			__HAL_GPIO_EXTI_CLEAR_IT(L_START_STOP_Pin);
			HAL_NVIC_ClearPendingIRQ(Start_Stop_IRQ);
			HAL_NVIC_EnableIRQ(Start_Stop_IRQ);
		}
	}
	else
	{
		// Возврат в режим SETTINGS_MODE
		ts.start = ts.cal_was_running;
		ts.first_entry = true;
		ts.start_tick = HAL_GetTick();
		if (ts.start)
		{
			Start_Integrator_Processing();
		}
	}

	printf("50Hz calibration done (%u periods, P-P ripple: %.1f parrots). Subtraction ON (ch_mode=%u).\n",
		   ts.cal_50hz_periods, (max_v - min_v), ts.ch_mode);
}

/*
 * Запуск калибровки сетевой помехи 50 Гц на N периодов (1..10).
 * Всегда выполняется на одном интеграторе (Канал 1, ch_mode = 1) в режиме SETTINGS_MODE,
 * а по окончании автоматически восстанавливает исходные ch_mode и mode.
 */
void Start_50Hz_Calibration(uint8_t periods)
{
	if (ts.adc_period_us < ADC_MIN_PERIOD_US)
	{
		printf("ERROR: set adc_period >= %u us before 50Hz calibration\n", ADC_MIN_PERIOD_US);
		return;
	}
	if (periods < MAINS_CAL_MIN_PERIODS || periods > MAINS_CAL_MAX_PERIODS)
	{
		printf("ERROR: cal_50hz must be 0..%u\n", MAINS_CAL_MAX_PERIODS);
		return;
	}

	// Останавливаем текущие измерения на время подготовки калибровки
	HAL_NVIC_DisableIRQ(Start_Stop_IRQ);
	Stop_Comparator();
	Abort_ADC_Cycle();
	Stop_ADC();
	Reset_Integrator();
	Reset_Moving_Window();

	// Сохраняем исходные режимы (mode и ch_mode) и состояние старта для автовозврата
	ts.cal_saved_mode = ts.mode;
	ts.cal_saved_ch_mode = ts.ch_mode;
	ts.cal_was_running = ts.start;
	ts.cal_50hz_periods = periods;
	cal_current_period = 0;

	memset(cal_sum_rate, 0, sizeof(cal_sum_rate));
	memset(cal_hits, 0, sizeof(cal_hits));
	memset(mains_rate_table, 0, sizeof(mains_rate_table));

	// Принудительно переводим в одноканальный режим (Канал 1) и SETTINGS_MODE
	ts.ch_mode = 1U;
	ts.mode = 0U;
	dose_parse_data(&(ts.mode));

	ts.adc_dose = 0;
	ts.pulse_dose = 0;
	ts.pulses = 0;
	ts.last_adc = 0;
	ts.comparator_triggered = false;
	ts.stop_sync = false;
	ts.sync_window_active = false;
	ts.target_reached = false;
	ts.first_entry = false; // Блокируем штатный вывод send_data_test() на время калибровки
	__HAL_TIM_SET_COUNTER(&pulse_cnt, 0);

	ts.comp_50hz_enabled = false;
	ts.cal_50hz_active = true;
	ts.start = true;

	Update_50Hz_Phase_Background();
	Processing_Timer(START_TIMER, &tim.cal_period);
	Start_Integrator_Processing();

	printf("50Hz calibration started on Ch1 (%u x 20 ms, adc_period=%lu us)...\n",
		   periods, ts.adc_period_us);
}

void Stop_50Hz_Compensation(void)
{
	bool was_calibrating = ts.cal_50hz_active;

	ts.cal_50hz_active = false;
	ts.comp_50hz_enabled = false;
	ts.cal_50hz_periods = 0;
	memset(mains_rate_table, 0, sizeof(mains_rate_table));

	if (was_calibrating)
	{
		Stop_Comparator();
		Abort_ADC_Cycle();
		Stop_ADC();
		Reset_Integrator();
		Reset_Moving_Window();

		ts.adc_dose = 0;
		ts.pulse_dose = 0;
		ts.pulses = 0;
		ts.last_adc = 0;
		__HAL_TIM_SET_COUNTER(&pulse_cnt, 0);

		ts.ch_mode = (ts.cal_saved_ch_mode == 2U) ? 2U : 1U;
		ts.mode = ts.cal_saved_mode;
		dose_parse_data(&(ts.mode));

		if (ts.mode == 1U)
		{
			ts.start = ts.cal_was_running;
			ts.sync_window_active = false;
			ts.stop_sync = false;
			if (ts.start)
			{
				__HAL_GPIO_EXTI_CLEAR_IT(L_START_STOP_Pin);
				HAL_NVIC_ClearPendingIRQ(Start_Stop_IRQ);
				HAL_NVIC_EnableIRQ(Start_Stop_IRQ);
			}
		}
		else
		{
			ts.start = ts.cal_was_running;
			ts.first_entry = true;
			ts.start_tick = HAL_GetTick();
			if (ts.start)
			{
				Start_Integrator_Processing();
			}
		}
	}

	printf("50Hz compensation OFF\n");
}


/*
 * Контроль границ периодов 20 мс во время калибровки (вызывается из main.c).
 * По истечении каждых 20 000 мкс полностью перезаряжает Канал 1 с замером новой полки
 * (фаза 50 Гц в DWT->CYCCNT при этом не сбрасывается!) и запускает следующий период.
 */
void Process_50Hz_Calibration_Loop(void)
{
	if (!ts.cal_50hz_active)
	{
		return;
	}
	if (Processing_Timer(CHECK_TIMER, &tim.cal_period) >= MAINS_PERIOD_US)
	{
		cal_current_period++;
		if (cal_current_period >= ts.cal_50hz_periods)
		{
			Finish_50Hz_Calibration();
			return;
		}

		// Полный перезаряд Канала 1 с обновлением стартовой "полки" между периодами 20 мс
		Stop_Comparator();
		Abort_ADC_Cycle();
		Stop_ADC();
		Processing_Timer(START_TIMER, &tim.cal_period);
		Start_Integrator_Processing();
	}
}

/*
 * Вычитает табличную сетевую помеху 50 Гц из сырого приращения АЦП raw_delta
 * за интервал длительностью dt_us (используется для шагов пилы, пиков компаратора и точки B).
 */
int32_t Apply_50Hz_Correction(int32_t raw_delta, uint32_t dt_us)
{
	if (!ts.comp_50hz_enabled || ts.cal_50hz_active || dt_us == 0U)
	{
		return raw_delta;
	}
	uint32_t phase_end_us = Get_50Hz_Phase_Us();
	uint32_t half_dt = dt_us / 2U;
	uint32_t phase_mid_us = (phase_end_us + MAINS_PERIOD_US - (half_dt % MAINS_PERIOD_US)) % MAINS_PERIOD_US;

	float mains_rate = Get_Interpolated_Mains_Rate(phase_mid_us);
	int32_t noise_delta = (int32_t)lroundf(mains_rate * (float)dt_us);
	return raw_delta - noise_delta;
}

void Reset_Moving_Window(void)
{
	win_idx = 0;
	win_count = 0;
	win_sum = 0;
	memset(win_buf, 0, sizeof(win_buf));
}
static int32_t Update_And_Get_Avg_Delta(int32_t new_delta)
{
	if (new_delta < 0)
	{
		new_delta = 0;
	}
	uint8_t n = (ts.win_n > 0 && ts.win_n <= MAX_WIN_SIZE) ? ts.win_n : DEFAULT_WIN_SIZE;
	if (win_count < n)
	{
		win_buf[win_idx] = new_delta;
		win_sum += new_delta;
		win_idx = (win_idx + 1) % n;
		win_count++;
	}
	else
	{
		win_sum -= win_buf[win_idx];
		win_buf[win_idx] = new_delta;
		win_sum += new_delta;
		win_idx = (win_idx + 1) % n;
	}
	return (int32_t)(win_sum / (int64_t)win_count);
}
/* Единая функция расчёта шага дозы, фазовой калибровки/вычитания 50 Гц и предиктивной отсечки */
static int32_t Accumulate_And_Check_Reset(uint16_t data)
{
	__disable_irq();
	// Если за время между срабатыванием TIM2 и входом сюда сработал компаратор,
	// этот отсчёт относится к уже завершённой пиле — игнорируем его
	if (ts.comparator_triggered)
	{
		ts.comparator_triggered = false;
		ts.last_sample_cyc = DWT->CYCCNT;
		__enable_irq();
		return 0;
	}
	uint32_t now_cyc = DWT->CYCCNT;
	uint32_t dt_us = (now_cyc - ts.last_sample_cyc) / TO_US;
	ts.last_sample_cyc = now_cyc;
	// Знаковое приращение АЦП (может быть отрицательным при сильной сетевой наводке и малом токе)
	int32_t delta_adc = (int32_t)data - (int32_t)ts.last_adc;
	ts.last_adc = data;
	__enable_irq();
	// Защита от аномального отрицательного скачка сброса пилы (например, если сброс произошёл вне штатного пути)
	if (delta_adc < RAMP_RESET_GLITCH_THR)
	{
		delta_adc = 0;
	}
	// Вычисляем фазу середины интервала интегрирования текущего шага
	uint32_t phase_end_us = Get_50Hz_Phase_Us();
	uint32_t half_dt = (dt_us > 0U) ? (dt_us / 2U) : 0U;
	uint32_t phase_mid_us = (phase_end_us + MAINS_PERIOD_US - (half_dt % MAINS_PERIOD_US)) % MAINS_PERIOD_US;
	/* --- ЭТАП A: Если идёт калибровка 50 Гц — записываем скорость наводки в фазовый профиль --- */
	if (ts.cal_50hz_active && dt_us > 0U)
	{
		uint32_t bin = (phase_mid_us / MAINS_BIN_US) % MAINS_BINS;
		double rate = (double)delta_adc / (double)dt_us;
		cal_sum_rate[bin] += rate;
		cal_hits[bin]++;
	}
	/* --- ЭТАП B: Если компенсация 50 Гц активна — вычитаем табличную помеху в текущей фазе --- */
	delta_adc = Apply_50Hz_Correction(delta_adc, dt_us);
	ts.adc_dose += (int64_t)delta_adc;
	if (ts.arr_en && k < (int)TEST_ARR_MAX_LEN)
	{
		test_arr[k++] = ts.adc_dose;
	}

	// 2. Проверяем целевую дозу (высший приоритет, не активна во время калибровки)
	if (!ts.cal_50hz_active && ts.target_dose_en && ts.target_dose > 0 && ts.adc_dose >= ts.target_dose)
	{
		ts.target_reached = true;
	}
	// 3. Предиктивный сброс по АЦП (если выбран rst_mode == 1)
	if (ts.rst_mode == 1 && !ts.target_reached && !ts.stop_sync)
	{
		int32_t avg_delta = Update_And_Get_Avg_Delta(delta_adc);
		int32_t thresh_code = (int32_t)((INTEGRATOR_COMP_VOLT / INTEGRATOR_ADC_VOLT) * (float)MAX_ADC);
		if (((int32_t)data + avg_delta) >= thresh_code)
		{
			uint16_t peak_adc = Restart_Ramp_Cycle(true);
			int32_t peak_rem = (int32_t)peak_adc - (int32_t)data;
			if (peak_rem < RAMP_RESET_GLITCH_THR)
			{
				peak_rem = 0;
			}
			peak_rem = Apply_50Hz_Correction(peak_rem, INT_PEAK_SETTLE_US);
			ts.adc_dose += (int64_t)peak_rem;
			if (!ts.cal_50hz_active && ts.target_dose_en && ts.target_dose > 0 && ts.adc_dose >= ts.target_dose)
			{
				ts.target_reached = true;
				Set_Channel_State(ts.active_ch, HOLD_ADC);
			}
			else
			{
				Set_Channel_State(ts.active_ch, START_INTEGRATING);
				if (ts.adc_period_us >= ADC_MIN_PERIOD_US)
				{
					Start_ADC();
				}
			}
		}
	}
	return delta_adc;
}
void Process_ADC_data_sync(uint16_t data)
{
	ts.pulses = __HAL_TIM_GET_COUNTER(&pulse_cnt);
	ts.temp_pulses = ts.pulses - ts.last_pulses;
	ts.last_pulses = ts.pulses;
	ts.pulse_dose = ts.pulses;
	ts.temp_adc = Accumulate_And_Check_Reset(data);
}
void Process_ADC_data_for_settings(uint16_t data)
{
	ts.pulses = __HAL_TIM_GET_COUNTER(&pulse_cnt);
	ts.last_pulses = ts.pulses;
	ts.pulse_dose = ts.pulses;
	ts.temp_adc = Accumulate_And_Check_Reset(data);
	uint32_t comp_code =
		(uint32_t)((INTEGRATOR_COMP_VOLT / INTEGRATOR_ADC_VOLT) * (float)MAX_ADC);
	ts.temp_dose = (uint64_t)ts.pulses * comp_code;
	ts.mix_dose = ts.temp_dose + data;
	// Во время калибровки 50 Гц штатный периодический вывод в UART подавляется
	if (dosimeter_mode == SETTINGS_MODE && ts.first_entry == true && !ts.cal_50hz_active)
	{
		if ((HAL_GetTick() - ts.start_tick) >= ts.time_update)
		{
			send_data_test();
			ts.start_tick = HAL_GetTick();
		}
	}
}
/* ========================================================================== /
/                 СЛОЙ 4: СТАТИСТИКА, ТЕЛЕМЕТРИЯ И ПРОТОКОЛ                  /
/ ========================================================================== */
static int append_stats_10(char *dst, size_t max_len, double new_val, bool reset)
{
	static double samples[STATS_WINDOW_SIZE];
	static int idx = 0;
	if (reset)
	{
		idx = 0;
		return 0;
	}
	samples[idx++] = new_val;
	if (idx < (int)STATS_WINDOW_SIZE)
	{
		return 0;
	}

	double min_v = samples[0], max_v = samples[0], sum = 0.0;
	for (int i = 0; i < (int)STATS_WINDOW_SIZE; i++)
	{
		if (samples[i] < min_v)
			min_v = samples[i];
		if (samples[i] > max_v)
			max_v = samples[i];
		sum += samples[i];
	}

	double mean = sum / (double)STATS_WINDOW_SIZE;
	double pp = max_v - min_v;
	double pp_pct = (mean != 0.0) ? (pp / fabs(mean)) * 100.0 : 0.0;
	double sq_sum = 0.0;
	for (int i = 0; i < (int)STATS_WINDOW_SIZE; i++)
	{
		double diff = samples[i] - mean;
		sq_sum += diff * diff;
	}
	double sigma = sqrt(sq_sum / (double)STATS_WINDOW_SIZE);
	double sigma_pct = (mean != 0.0) ? (sigma / fabs(mean)) * 100.0 : 0.0;
	idx = 0;

	return snprintf(dst, max_len, "--- STATS (%u samples) ---\n"
								  "Mean:  %.3f\n"
								  "P-P:   %.3f (%.2f%%)\n"
								  "Gauss: %.3f (%.2f%%)\n"
								  "--------------------------\n",
					STATS_WINDOW_SIZE, mean, pp, pp_pct, sigma, sigma_pct);
}
void Reset_Stats(void)
{
	append_stats_10(NULL, 0, 0.0, true);
}
void send_data_test(void)
{
	uint32_t pulses_sec = ts.pulses - ts.last_pulses_sec;
	int64_t adc_sec = (int64_t)ts.adc_dose - ts.last_adc_sec;
	ts.last_pulses_sec = ts.pulses;
	ts.last_adc_sec = (int64_t)ts.adc_dose;
	int64_t adc_per_pulse =
		(pulses_sec > 0) ? (adc_sec / (int64_t)pulses_sec) : 0;
	double dt_sec =
		(ts.time_update > 0) ? ((double)ts.time_update * 1e-3) : 1.0;
	double q_full_adc = CAPACITOR * 1e-12 * INTEGRATOR_ADC_VOLT;
	double q_per_pulse = CAPACITOR * 1e-12 * INTEGRATOR_COMP_VOLT;
	double comp_code = (double)MAX_ADC * (INTEGRATOR_COMP_VOLT / INTEGRATOR_ADC_VOLT);
	double pdose_parrots = (double)ts.pulses * comp_code;
	double mdose_parrots = pdose_parrots + (double)ts.data;
	uint32_t mix_rem = (uint32_t)ts.data;
	double current_nA_pulse = ((pulses_sec * q_per_pulse) / dt_sec) * 1e9;
	double current_nA_adc = (((adc_sec / (double)MAX_ADC) * q_full_adc) / dt_sec) * 1e9;
	int n = snprintf(buf, sizeof(buf), "[%lu]\n"
									   "          %-15s %-10s\n"
									   "adose     %-15lld %-15.3f\n"
									   "pdose     %-15.3f %-15lu\n"
									   "mdose     %-15.3f %-15.3f\n\n"
									   "pulses/int  %lu\n"
									   "adc/int     %lld\n"
									   "adc/pulse   %lld\n"
									   "mix_rem     %lu\n\n"
									   "acurrent     %f nA\n"
									   "pcurrent     %f nA\n\n",
					 ts.cnt++, "parrots", "pulses",
					 (long long)ts.adc_dose,
					 (comp_code > 0.0) ? ((double)ts.adc_dose / comp_code) : 0.0,
					 pdose_parrots, (unsigned long)ts.pulses, mdose_parrots,
					 (comp_code > 0.0) ? (mdose_parrots / comp_code) : 0.0, pulses_sec,
					 (long long)adc_sec, (long long)adc_per_pulse,
					 (unsigned long)mix_rem, current_nA_adc, current_nA_pulse);
	if (n > 0 && n < (int)sizeof(buf) - 1)
	{
		n += append_stats_10(buf + n, sizeof(buf) - n, (double)adc_sec, false);
	}
	if (ts.arr_en && n > 0 && n < (int)sizeof(buf) - 32)
	{
		n += snprintf(buf + n, sizeof(buf) - n, "array (%d): ", k);
		for (int i = 0; i < k && n < (int)sizeof(buf) - 16; i++)
		{
			n += snprintf(buf + n, sizeof(buf) - n, "%lld ",
						  (long long)test_arr[i]);
		}
		n += snprintf(buf + n, sizeof(buf) - n, "\n");
	}
	k = 0;
	print_UART(out_uart, (uint8_t *)buf, n);
}
void send_data_sync(void)
{
	int64_t adc_per_pulse =
		(ts.pulse_dose > 0) ? (ts.adc_dose / (int64_t)ts.pulse_dose) : 0;
	double comp_code = (double)MAX_ADC * (INTEGRATOR_COMP_VOLT / INTEGRATOR_ADC_VOLT);
	double pdose_parrots = (double)ts.pulse_dose * comp_code;
	static int64_t prev_adc = 0;
	double dev_percent =
		(prev_adc > 0) ? (((double)((int64_t)ts.adc_dose - prev_adc) / (double)prev_adc) * 100.0) : 0.0;
	prev_adc = (int64_t)ts.adc_dose;
	uint32_t period = Processing_Timer(CHECK_TIMER, &tim.spot);
	double dt_sec = (period > 0) ? ((double)period * 1e-6) : 1e-6;
	double q_full_adc = CAPACITOR * 1e-12 * INTEGRATOR_ADC_VOLT;
	double q_per_pulse = CAPACITOR * 1e-12 * INTEGRATOR_COMP_VOLT;
	double current_amps_pulse = (ts.pulse_dose * q_per_pulse) / dt_sec;
	double current_amps_adc = ((ts.adc_dose / (double)MAX_ADC) * q_full_adc) / dt_sec;
	int n = snprintf(buf, sizeof(buf), "[%lu]\n"
									   "          %-15s %-10s\n"
									   "adose     %-15lld %-15.3f\n"
									   "pdose     %-15.3f %-15lld\n\n"
									   "dev       %.2f%%\n"
									   "adc/pulse %lld\n\n"
									   "impulse time %lu us\n"
									   "acurrent     %.3f nA\n"
									   "pcurrent     %.3f nA\n\n",
					 ts.cnt++, "parrots", "pulses",
					 (long long)ts.adc_dose,
					 (comp_code > 0.0) ? ((double)ts.adc_dose / comp_code) : 0.0,
					 pdose_parrots, (long long)ts.pulse_dose, dev_percent,
					 (long long)adc_per_pulse, period, current_amps_adc * 1e9,
					 current_amps_pulse * 1e9);
	if (n > 0 && n < (int)sizeof(buf) - 1)
	{
		n += append_stats_10(buf + n, sizeof(buf) - n, (double)ts.adc_dose,
							 false);
	}
	if (ts.arr_en && n > 0 && n < (int)sizeof(buf) - 32)
	{
		n += snprintf(buf + n, sizeof(buf) - n, "array (%d): ", k);
		for (int i = 0; i < k && n < (int)sizeof(buf) - 16; i++)
		{
			n += snprintf(buf + n, sizeof(buf) - n, "%lld ",
						  (long long)test_arr[i]);
		}
		n += snprintf(buf + n, sizeof(buf) - n, "\n");
	}
	k = 0;
	print_UART(out_uart, (uint8_t *)buf, n);
}
inline void Read_ADC(void)
{
	__disable_irq();
	HAL_StatusTypeDef status = HAL_SPI_Receive(&adc_spi, (uint8_t *)&(ts.data), 1, ADC_SPI_TIMEOUT_MS);
	__enable_irq();
	if (status != HAL_OK)
	{
		return;
	}
	if (!ts.start)
		return;
	switch (dosimeter_mode)
	{
	case SYNC_MODE:
		if (ts.start_stop == false)
		{
			ts.sync_latch_low = false;
			Process_ADC_data_sync(ts.data);
		}
		break;
	case SETTINGS_MODE:
		Process_ADC_data_for_settings(ts.data);
		break;
	default:
		break;
	}
}
void dose_parse_data(uint8_t *data)
{
	switch (*data)
	{
	case 1:
		dosimeter_mode = SYNC_MODE;
		ts.sync_latch_low = false;
		break;
	case 0:
		dosimeter_mode = SETTINGS_MODE;
		ts.sync_latch_high = false;
		break;
	}
}
void tx_processing(void)
{
	ts.uart_lock = false;
	HAL_GPIO_WritePin(UART_RE_DE_GPIO_Port, UART_RE_DE_Pin, RESET);
}