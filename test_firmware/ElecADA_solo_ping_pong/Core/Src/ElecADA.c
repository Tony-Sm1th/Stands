#include "ElecADA.h"

/* ========================================================================== */
/*                       ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ И БУФЕРЫ                       */
/* ========================================================================== */
extern float CAPACITOR;
extern float INTEGRATOR_ADC_VOLT;
extern float INTEGRATOR_COMP_VOLT;
extern DMA_HandleTypeDef hdma_usart3_tx;

DOSIMETER_MODE dosimeter_mode = SETTINGS_MODE;
uint16_t MAX_ADC = 65535;
ADC_STATE adc_state = RESET_ADC;
Timers_t tim = { 0 };

Testing_t ts = { .time_update = 1000, .win_n = 8, .rst_mode = 0, .ch_mode = 1,
		.first_entry = true, .start = false };

static char buf[10000] = { 0 };
static int64_t test_arr[10000] = { 0 };
static int k = 0;

/* Буфер скользящего окна для предиктивного сброса по АЦП */
static int32_t win_buf[MAX_WIN_SIZE] = { 0 };
static uint8_t win_idx = 0;
static uint8_t win_count = 0;
static int64_t win_sum = 0;

/* ========================================================================== */
/*             СЛОЙ 1: УПРАВЛЕНИЕ АППАРАТУРОЙ (КЛЮЧИ, АЦП, КОМПАРАТОР)       */
/* ========================================================================== */

static inline void Set_Mux_Channel(uint8_t ch) {
	HAL_GPIO_WritePin(MUX_CH_GPIO_Port, MUX_CH_Pin,
			(ch == 0) ? GPIO_PIN_RESET : GPIO_PIN_SET);
}

void Set_Channel_State(uint8_t ch, ADC_STATE state) {
	GPIO_TypeDef *in_port = (ch == 0) ? MCU1_S2_GPIO_Port : MCU2_S1_GPIO_Port;
	uint16_t in_pin = (ch == 0) ? MCU1_S2_Pin : MCU2_S1_Pin;
	GPIO_TypeDef *rst_port = (ch == 0) ? MCU1_S1_GPIO_Port : MCU2_S2_GPIO_Port;
	uint16_t rst_pin = (ch == 0) ? MCU1_S1_Pin : MCU2_S2_Pin;

	/* Единая полярность для обоих каналов: 0 (RESET) = замкнут, 1 (SET) = разомкнут */
	switch (state) {
	case HOLD_ADC:
	case PRE_INT_HOLD_ADC:
		HAL_GPIO_WritePin(in_port, in_pin, GPIO_PIN_SET); // Входной S1 разомкнут
		HAL_GPIO_WritePin(rst_port, rst_pin, GPIO_PIN_SET); // Сброс S2 разомкнут
		break;

	case RESET_ADC:
		HAL_GPIO_WritePin(in_port, in_pin, GPIO_PIN_SET); // Входной S1 разомкнут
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

void Set_ADC_switches(ADC_STATE state) {
	Set_Channel_State(0, state);
}

void Start_ADC(void) {
	HAL_GPIO_WritePin(L_ERROR_GPIO_Port, L_ERROR_Pin, SET);

	// 1. Останавливаем счётчик (сбрасываем бит Counter Enable) перед сменой настроек
	adc_tim->CR1 &= ~TIM_CR1_CEN;
	adc_tim->CR1 &= ~TIM_CR1_OPM; // Всегда циклический режим (никакого аппаратного OPM!)

	// 2. Обнуляем текущий счётчик времени (начинаем цикл с 0 мкс)
	adc_tim->CNT = 0;

	// 3. Задаём длительность фазы выборки (CNV = 0) равной 2 мкс (по даташиту AD7685 нужно >= 1.8 мкс)
	adc_tim->CCR1 = 2;

	if (ts.adc_period == 0) {
		// --- БЫСТРЫЙ РЕЖИМ (adc_period == 0) ---
		// 4а. Полная длина цикла = ARR + 1 = 4 + 1 = 5 мкс (2 мкс выборка CNV=0 + 3 мкс конверсия CNV=1)
		adc_tim->ARR = 4;
	} else {
		// --- РЕЖИМ ЖЁСТКОГО ФИКСИРОВАННОГО ПЕРИОДА (adc_period >= 6 мкс) ---
		// 4б. Полная длина цикла = ARR + 1 = ts.adc_period мкс (2 мкс CNV=0 + остаток времени CNV=1)
		adc_tim->ARR = ts.adc_period - 1;
	}

	adc_tim->EGR = TIM_EGR_UG; // Принудительно загружаем ARR и CCR1 в теневые регистры!
	// 5. Подключаем выход ШИМ (Channel 1 Output Enable) к физической ножке CNV АЦП
	adc_tim->CCER |= TIM_CCER_CC1E;

	// 6. Очищаем старый флаг окончания цикла (Update Interrupt Flag), чтобы не поймать ложное прерывание
	adc_tim->SR = ~TIM_SR_UIF;

	// 7. Разрешаем прерывание по окончанию цикла (Update Interrupt Enable -> вызовет HAL_TIM_PeriodElapsedCallback)
	adc_tim->DIER |= TIM_DIER_UIE;

	// 8. Запускаем счётчик таймера (пошёл отсчёт цикла)
	adc_tim->CR1 |= TIM_CR1_CEN;
}

void Stop_ADC(void) {
	// Если включено вычитание 50 Гц, таймер TIM2 нельзя полностью останавливать — он должен вести фазу сети!
	if (ts.noise_sub_en && ts.adc_period >= 6 && ts.noise_len > 0) {
		// Отключаем выход ШИМ от ножки CNV (АЦП больше не запускается и не дёргается)
		adc_tim->CCER &= ~TIM_CCER_CC1E;
		// Переводим в непрерывный циклический режим (сбрасываем One-Pulse Mode)
		adc_tim->CR1 &= ~TIM_CR1_OPM;
		// Ставим период равным шагу сетки 50 Гц (ts.adc_period мкс)
		adc_tim->ARR = ts.adc_period - 1;
		// Оставляем прерывание включённым, чтобы в фоне тикал указатель фазы Tick_50Hz_Phase()
		adc_tim->DIER |= TIM_DIER_UIE;
		// Запускаем холостой ход таймера
		adc_tim->CR1 |= TIM_CR1_CEN;
	} else {
		// Если фильтр 50 Гц выключен — полностью останавливаем таймер и его прерывания штатным HAL
		HAL_TIM_Base_Stop_IT(&adc_timer);
		HAL_TIM_PWM_Stop_IT(&adc_timer, adc_channel);
	}
}

void Abort_ADC_Cycle(void) {
	// Принудительно останавливаем счётчик (сбрасываем Counter Enable)
	adc_tim->CR1 &= ~TIM_CR1_CEN;
	// Запрещаем прерывание по окончанию цикла (чтобы не вклинилось в SPI1)
	adc_tim->DIER &= ~TIM_DIER_UIE;
	// Сбрасываем аппаратный флаг завершения цикла
	adc_tim->SR = ~TIM_SR_UIF;
	// Сбрасываем программный флаг готовности данных для while(1)
	ts.adc_ready = false;
}

uint16_t Measure_ADC_Immediate(void) {
	uint16_t val = 0;

	// 1. Глушим любой текущий такт таймера и запрещаем его прерывания
	Abort_ADC_Cycle();

	// 2. Включаем режим одиночного импульса (One-Pulse Mode) для разового замера
	adc_tim->CR1 |= TIM_CR1_OPM;
	// 3. Задаём 2 мкс на заряд входного конденсатора АЦП (CNV = 0)
	adc_tim->CCR1 = 2;
	// 4. Задаём полную длину замера 5 мкс (ARR = 4 -> 2 мкс выборка + 3 мкс конверсия CNV = 1)
	adc_tim->ARR = 4;
	// 5. Сбрасываем счётчик в 0
	adc_tim->CNT = 0;
	// 6. Подключаем выход к ножке CNV АЦП
	adc_tim->EGR = TIM_EGR_UG;
	adc_tim->CCER |= TIM_CCER_CC1E;
	adc_tim->SR = ~TIM_SR_UIF;

	// 7. Запускаем одиночный замер
	adc_tim->CR1 |= TIM_CR1_CEN;

	// 8. Ждём в цикле, пока таймер не досчитает до ARR (пока аппаратный флаг UIF не станет 1)
	while ((adc_tim->SR & TIM_SR_UIF) == 0) {
		__NOP();
	}

	// 9. Очищаем флаг завершения цикла
	adc_tim->CR1 &= ~TIM_CR1_CEN; // Останавливаем после 1 цикла
	adc_tim->SR = ~TIM_SR_UIF;

	// 10. В критической секции (без прерываний) вычитываем 16 бит из АЦП по SPI1
	__disable_irq();
	HAL_SPI_Receive(&adc_spi, (uint8_t*) &val, 1, 10);
	__enable_irq();

	return val;
}

void Start_Comparator(void) {
	// Гарантируем, что сам аппаратный счётчик TIM5 запущен в фоне
	__HAL_TIM_ENABLE(&pulse_cnt);

	if (ts.rst_mode == 1) {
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

void Stop_Comparator(void) {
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

void Start_Integrator_Processing(void) {
	ts.active_ch = 0;

	if (ts.ch_mode == 2) {
		/* --- РЕЖИМ 2 КАНАЛА ("ПИНГ-ПОНГ") --- */
		// 1. Разряжаем оба канала одновременно (4 мкс)
		Set_Channel_State(0, RESET_ADC);
		Set_Channel_State(1, RESET_ADC);
		delay_us(4);

		// 2. Переводим оба в Pre-Int Hold (2 мкс)
		Set_Channel_State(0, PRE_INT_HOLD_ADC);
		Set_Channel_State(1, PRE_INT_HOLD_ADC);
		delay_us(2);

		// 3. Предварительно замеряем стартовую "полку" Канала 2 (пока пучка ещё нет)
		Set_Mux_Channel(1);
		delay_us(1);
		ts.ch_base[1] = Measure_ADC_Immediate();

		// 4. Возвращаем DG419DJ на Канал 1 и запускаем штатный замер Точки (A) в while(1)
		Set_Mux_Channel(0);
		ts.is_pre_int_measure = true;
		Start_ADC();
	} else {
		/* --- РЕЖИМ 1 КАНАЛ (старая логика без изменений) --- */
		Set_Mux_Channel(0);
		Set_Channel_State(1, RESET_ADC); // Второй канал заперт в разряде

		Set_Channel_State(0, RESET_ADC);
		delay_us(4);
		Set_Channel_State(0, PRE_INT_HOLD_ADC);
		delay_us(2);

		ts.is_pre_int_measure = true;
		Start_ADC();
	}
}

void Stop_Integrator_Processing(void) {
	Stop_Comparator();
	Set_ADC_switches(HOLD_ADC);
	Start_ADC();
	delay_us(6);
	Set_ADC_switches(RESET_ADC);
}

void Reset_Integrator(void) {
	Stop_Comparator();
	Set_Mux_Channel(0);
	Set_Channel_State(0, CLOSE_BOTH); // Канал 1 держит вход разряженным на виртуальную землю
	Set_Channel_State(1, RESET_ADC);  // Канал 2 отвязан от входа и разряжен
	ts.active_ch = 0;
}

uint16_t Restart_Ramp_Cycle(bool measure_peak) {
	uint16_t peak_adc = 0;

	if (ts.ch_mode == 2) {
		/* --- ЭСТАФЕТА БЕЗ ПОТЕРИ ЗАРЯДА ("ПИНГ-ПОНГ") --- */
		uint8_t old_ch = ts.active_ch;
		uint8_t new_ch = old_ch ^ 1; // 0 <-> 1

		// 1. Make-Before-Break: сначала подключаем новый канал к току, затем замораживаем старый в HOLD
		Set_Channel_State(new_ch, START_INTEGRATING);
		__NOP();
		__NOP();
		__NOP();
		Set_Channel_State(old_ch, HOLD_ADC);

		// 2. Пока DG419DJ ещё смотрит на замороженный old_ch, считываем его пик
		// (new_ch в это время уже непрерывно копит заряд пучка!)
		if (measure_peak) {
			delay_us(2);
			peak_adc = Measure_ADC_Immediate();
		}

		// 3. Перебрасываем DG419DJ на новый активный канал
		Set_Mux_Channel(new_ch);
		ts.active_ch = new_ch;
		ts.last_adc = ts.ch_base[new_ch];

		// 4. В фоне разряжаем отработавший old_ch и ставим в PRE_INT_HOLD ждать следующей очереди
		Set_Channel_State(old_ch, RESET_ADC);
		delay_us(4);
		Set_Channel_State(old_ch, PRE_INT_HOLD_ADC);

		return peak_adc;
	} else {
		/* --- РЕЖИМ 1 КАНАЛ --- */
		if (measure_peak) {
			Set_Channel_State(0, HOLD_ADC);
			delay_us(2);
			peak_adc = Measure_ADC_Immediate();
		}

		Set_Channel_State(0, RESET_ADC);
		delay_us(4);

		Set_Channel_State(0, PRE_INT_HOLD_ADC);
		delay_us(2);
		ts.last_adc = Measure_ADC_Immediate();

		return peak_adc;
	}
}

/* ========================================================================== */
/*             СЛОЙ 3: СКОЛЬЗЯЩЕЕ ОКНО И МАТЕМАТИКА ИНТЕГРИРОВАНИЯ             */
/* ========================================================================== */

void Reset_Moving_Window(void) {
	win_idx = 0;
	win_count = 0;
	win_sum = 0;
	memset(win_buf, 0, sizeof(win_buf));
}

static int32_t Update_And_Get_Avg_Delta(int32_t new_delta) {
	if (new_delta < 0) {
		new_delta = 0;
	}
	uint8_t n = (ts.win_n > 0 && ts.win_n <= MAX_WIN_SIZE) ? ts.win_n : 8;

	if (win_count < n) {
		win_buf[win_idx] = new_delta;
		win_sum += new_delta;
		win_idx = (win_idx + 1) % n;
		win_count++;
	} else {
		win_sum -= win_buf[win_idx];
		win_buf[win_idx] = new_delta;
		win_sum += new_delta;
		win_idx = (win_idx + 1) % n;
	}
	return (int32_t) (win_sum / (int64_t) win_count);
}
static int64_t noise_accum[MAX_NOISE_SAMPLES] = { 0 };
static int32_t noise_profile[MAX_NOISE_SAMPLES] = { 0 };
static uint8_t cal_periods_target = 0;
static uint8_t cal_periods_done = 0;

/* Единая функция расчёта шага дозы и предиктивной отсечки для всех режимов */
static int32_t Accumulate_And_Check_Reset(uint16_t data) {
	__disable_irq();
	// Если за время между срабатыванием TIM2 и входом сюда сработал компаратор,
	// этот отсчёт относится к уже завершённой пиле — игнорируем его
	if (ts.comparator_triggered) {
		ts.comparator_triggered = false;
		__enable_irq();
		return 0;
	}

	int32_t raw_delta = (int32_t) data - (int32_t) ts.last_adc;
	ts.last_adc = data;
	__enable_irq();

	/* --- РЕЖИМ ЗАПИСИ ПРОФИЛЯ ПОМЕХИ 50 ГЦ --- */
	if (ts.noise_cal_active) {
		// Если произошёл сброс пилы (резкий провал вниз > 10000 отсчётов), шаг пропускаем
		if (raw_delta > -10000) {
			noise_accum[ts.noise_idx] += (int64_t) raw_delta;
		}
		ts.noise_idx++;
		if (ts.noise_idx >= ts.noise_len) {
			ts.noise_idx = 0;
			cal_periods_done++;
			if (cal_periods_done >= cal_periods_target) {
				// Усредняем накопленный профиль по числу периодов
				for (uint16_t i = 0; i < ts.noise_len; i++) {
					noise_profile[i] = (int32_t) (noise_accum[i]
							/ (int64_t) cal_periods_target);
				}
				ts.noise_cal_active = false;
				ts.noise_sub_en = true;
				ts.start = false;
				Reset_Integrator();
				Stop_ADC(); // Переведёт TIM2 в фоновый трекинг фазы 50 Гц
				if (dosimeter_mode == SYNC_MODE) {
					__HAL_GPIO_EXTI_CLEAR_IT(L_START_STOP_Pin);
					HAL_NVIC_ClearPendingIRQ(Start_Stop_IRQ);
					HAL_NVIC_EnableIRQ(Start_Stop_IRQ);
				}
				printf("50Hz calibration DONE! Subtraction ACTIVE.\n");
			}
		}
		return raw_delta;
	}
	/* --- ШТАТНЫЙ СЧЁТ ДОЗЫ --- */
	int32_t delta_adc = (raw_delta < 0) ? 0 : raw_delta;
	// Вычитание 50 Гц выполняется ТОЛЬКО в SYNC_MODE при активном профиле
	if (dosimeter_mode == SYNC_MODE && ts.noise_sub_en && ts.noise_len > 0) {
		delta_adc -= noise_profile[ts.noise_idx];
		ts.noise_idx = (ts.noise_idx + 1) % ts.noise_len;
	}

	__disable_irq();
	ts.adc_dose += (int64_t) delta_adc;
	__enable_irq();

	if (ts.arr_en && k < 10000) {
		test_arr[k++] = ts.adc_dose;
	}

	// Проверяем целевую дозу (высший приоритет)
	if (ts.target_dose_en && ts.target_dose > 0
			&& ts.adc_dose >= ts.target_dose) {
		ts.target_reached = true;
	}

	// Предиктивный сброс по АЦП (если выбран rst_mode == 1)
	// ВАЖНО: Reset_Ramp_By_ADC() сам обновит ts.last_adc новым нулём,
	// поэтому после вызова этой функции ts.last_adc больше не трогаем!
	if (ts.rst_mode == 1 && !ts.target_reached && !ts.stop_sync) {
		int32_t avg_delta = Update_And_Get_Avg_Delta(delta_adc);
		int32_t thresh_code = (int32_t) ((INTEGRATOR_COMP_VOLT
				/ INTEGRATOR_ADC_VOLT) * (float) MAX_ADC);

		if (((int32_t) data + avg_delta) >= thresh_code) {
			uint16_t peak_adc = Restart_Ramp_Cycle(true);
			if (peak_adc > data) {
				ts.adc_dose += (int64_t) (peak_adc - data);
			}

			if (ts.target_dose_en && ts.target_dose > 0
					&& ts.adc_dose >= ts.target_dose) {
				ts.target_reached = true;
				Set_Channel_State(ts.active_ch, HOLD_ADC);
			} else {
				Set_Channel_State(ts.active_ch, START_INTEGRATING);
				if (ts.adc_period > 0) {
					Start_ADC(); // Перезапускаем циклический таймер после Measure_ADC_Immediate!
				}
			}
		}
	}

	return delta_adc;
}

void Process_ADC_data_sync(uint16_t data) {
	ts.pulses = __HAL_TIM_GET_COUNTER(&pulse_cnt);
	ts.temp_pulses = ts.pulses - ts.last_pulses;
	ts.last_pulses = ts.pulses;
	ts.pulse_dose = ts.pulses;

	ts.temp_adc = Accumulate_And_Check_Reset(data);
}

void Process_ADC_data_for_settings(uint16_t data) {
	ts.pulses = __HAL_TIM_GET_COUNTER(&pulse_cnt);
	ts.last_pulses = ts.pulses;
	ts.pulse_dose = ts.pulses;

	ts.temp_adc = Accumulate_And_Check_Reset(data);
	uint32_t comp_code =
			(uint32_t) ((INTEGRATOR_COMP_VOLT / INTEGRATOR_ADC_VOLT)
					* (float) MAX_ADC);
	ts.temp_dose = (uint64_t) ts.pulses * comp_code;

	ts.mix_dose = ts.temp_dose + data;

	if (dosimeter_mode == SETTINGS_MODE && ts.first_entry == true) {
		if ((HAL_GetTick() - ts.start_tick) >= ts.time_update) {
			send_data_test();
			ts.start_tick = HAL_GetTick();
		}
	}
}

void Stop_50Hz_Calibration(void) {
	ts.noise_cal_active = false;
	ts.noise_sub_en = false;
	ts.noise_len = 0;
	ts.noise_idx = 0;
	if (!ts.start) {
		Stop_ADC();
	}
}

void Start_50Hz_Calibration(uint8_t periods) {
	if (periods == 0) {
		Stop_50Hz_Calibration();
		printf("50Hz noise subtraction: OFF\n");
		return;
	}
	if (ts.adc_period < 6) {
		printf("ERROR: Set adc_period >= 5 us first! (current = %lu)\n",
				ts.adc_period);
		return;
	}
	uint32_t len = 20000U / ts.adc_period;
	if (len == 0 || len > MAX_NOISE_SAMPLES) {
		printf("ERROR: adc_period out of range for 50Hz buffer\n");
		return;
	}

	ts.noise_sub_en = false;
	ts.noise_len = (uint16_t) len;
	ts.noise_idx = 0;
	cal_periods_target = periods;
	cal_periods_done = 0;
	memset(noise_accum, 0, len * sizeof(int64_t));
	memset(noise_profile, 0, len * sizeof(int32_t));

	printf("Calibrating 50Hz noise (%u periods, %u samples/period)...\n",
			periods, ts.noise_len);

	// В Start_50Hz_Calibration перед Start_Integrator_Processing():
	HAL_NVIC_DisableIRQ(Start_Stop_IRQ); // Чтобы случайный импульс не сорвал калибровку 50 Гц
	ts.start_stop = false;
	ts.stop_sync = false;
	ts.sync_window_active = false;
	ts.target_reached = false;
	ts.noise_cal_active = true;
	ts.start = true;
	Start_Integrator_Processing();

}

// Вызывается в прерывании TIM2, когда плата в ожидании, чтобы не терять фазу 50 Гц
void Tick_50Hz_Phase(void) {
	if (ts.noise_sub_en && ts.noise_len > 0) {
		ts.noise_idx = (ts.noise_idx + 1) % ts.noise_len;
	}
}

/* ========================================================================== */
/*                 СЛОЙ 4: СТАТИСТИКА, ТЕЛЕМЕТРИЯ И ПРОТОКОЛ                  */
/* ========================================================================== */

static int append_stats_10(char *dst, size_t max_len, double new_val,
bool reset) {
	static double samples[10];
	static int idx = 0;

	if (reset) {
		idx = 0;
		return 0;
	}

	samples[idx++] = new_val;
	if (idx < 10) {
		return 0;
	}

	double min_v = samples[0], max_v = samples[0], sum = 0.0;
	for (int i = 0; i < 10; i++) {
		if (samples[i] < min_v)
			min_v = samples[i];
		if (samples[i] > max_v)
			max_v = samples[i];
		sum += samples[i];
	}

	double mean = sum / 10.0;
	double pp = max_v - min_v;
	double pp_pct = (mean != 0.0) ? (pp / fabs(mean)) * 100.0 : 0.0;
	double sq_sum = 0.0;
	for (int i = 0; i < 10; i++) {
		double diff = samples[i] - mean;
		sq_sum += diff * diff;
	}
	double sigma = sqrt(sq_sum / 10.0);
	double sigma_pct = (mean != 0.0) ? (sigma / fabs(mean)) * 100.0 : 0.0;
	idx = 0;

	return snprintf(dst, max_len, "--- STATS (10 samples) ---\n"
			"Mean:  %.3f\n"
			"P-P:   %.3f (%.2f%%)\n"
			"Gauss: %.3f (%.2f%%)\n"
			"--------------------------\n", mean, pp, pp_pct, sigma, sigma_pct);
}

void Reset_Stats(void) {
	append_stats_10(NULL, 0, 0.0, true);
}

void send_data_test(void) {
	uint32_t pulses_sec = ts.pulses - ts.last_pulses_sec;
	int64_t adc_sec = (int64_t) ts.adc_dose - ts.last_adc_sec;
	ts.last_pulses_sec = ts.pulses;
	ts.last_adc_sec = (int64_t) ts.adc_dose;

	int64_t adc_per_pulse =
			(pulses_sec > 0) ? (adc_sec / (int64_t) pulses_sec) : 0;

	double dt_sec =
			(ts.time_update > 0) ? ((double) ts.time_update * 1e-3) : 1.0;
	double q_full_adc = CAPACITOR * 1e-12 * INTEGRATOR_ADC_VOLT;
	double q_per_pulse = CAPACITOR * 1e-12 * INTEGRATOR_COMP_VOLT;
	double comp_code = (double) MAX_ADC
			* (INTEGRATOR_COMP_VOLT / INTEGRATOR_ADC_VOLT);

	double pdose_parrots = (double) ts.pulses * comp_code;
	double mdose_parrots = pdose_parrots + (double) ts.data;
	uint32_t mix_rem = (uint32_t) ts.data;

	double current_nA_pulse = ((pulses_sec * q_per_pulse) / dt_sec) * 1e9;
	double current_nA_adc = (((adc_sec / (double) MAX_ADC) * q_full_adc)
			/ dt_sec) * 1e9;

	int n = snprintf(buf, sizeof(buf), "[%lu]\n"
			"          %-15s %-10s\n"
			"adose     %-15llu %-15.3f\n"
			"pdose     %-15.3f %-15lu\n"
			"mdose     %-15.3f %-15.3f\n\n"
			"pulses/int  %lu\n"
			"adc/int     %lld\n"
			"adc/pulse   %lld\n"
			"mix_rem     %lu\n\n"
			"acurrent     %f nA\n"
			"pcurrent     %f nA\n\n", ts.cnt++, "parrots", "pulses",
			ts.adc_dose,
			(comp_code > 0.0) ? ((double) ts.adc_dose / comp_code) : 0.0,
			pdose_parrots, (unsigned long) ts.pulses, mdose_parrots,
			(comp_code > 0.0) ? (mdose_parrots / comp_code) : 0.0, pulses_sec,
			(long long) adc_sec, (long long) adc_per_pulse,
			(unsigned long) mix_rem, current_nA_adc, current_nA_pulse);

	if (n > 0 && n < (int) sizeof(buf) - 1) {
		n += append_stats_10(buf + n, sizeof(buf) - n, (double) adc_sec, false);
	}
	if (ts.arr_en && n > 0 && n < (int) sizeof(buf) - 32) {
		n += snprintf(buf + n, sizeof(buf) - n, "array (%d): ", k);
		for (int i = 0; i < k && n < (int) sizeof(buf) - 16; i++) {
			n += snprintf(buf + n, sizeof(buf) - n, "%lld ",
					(long long) test_arr[i]);
		}
		n += snprintf(buf + n, sizeof(buf) - n, "\n");
	}
	k = 0;
	print_UART(out_uart, (uint8_t*) buf, n);
}

void send_data_sync(void) {
	int64_t adc_per_pulse =
			(ts.pulse_dose > 0) ? (ts.adc_dose / (int64_t) ts.pulse_dose) : 0;
	double comp_code = (double) MAX_ADC
			* (INTEGRATOR_COMP_VOLT / INTEGRATOR_ADC_VOLT);
	double pdose_parrots = (double) ts.pulse_dose * comp_code;

	static int64_t prev_adc = 0;
	double dev_percent =
			(prev_adc > 0) ?
					(((double) ((int64_t) ts.adc_dose - prev_adc)
							/ (double) prev_adc) * 100.0) :
					0.0;
	prev_adc = (int64_t) ts.adc_dose;

	uint32_t period = Processing_Timer(false, &tim.spot);
	double dt_sec = (period > 0) ? ((double) period * 1e-6) : 1e-6;
	double q_full_adc = CAPACITOR * 1e-12 * INTEGRATOR_ADC_VOLT;
	double q_per_pulse = CAPACITOR * 1e-12 * INTEGRATOR_COMP_VOLT;

	double current_amps_pulse = (ts.pulse_dose * q_per_pulse) / dt_sec;
	double current_amps_adc = ((ts.adc_dose / (double) MAX_ADC) * q_full_adc)
			/ dt_sec;

	int n = snprintf(buf, sizeof(buf), "[%lu]\n"
			"          %-15s %-10s\n"
			"adose     %-15llu %-15.3f\n"
			"pdose     %-15.3f %-15lld\n\n"
			"dev       %.2f%%\n"
			"adc/pulse %lld\n\n"
			"impulse time %lu us\n"
			"acurrent     %.3f nA\n"
			"pcurrent     %.3f nA\n\n", ts.cnt++, "parrots", "pulses",
			(long long) ts.adc_dose,
			(comp_code > 0.0) ? ((double) ts.adc_dose / comp_code) : 0.0,
			pdose_parrots, (long long) ts.pulse_dose, dev_percent,
			(long long) adc_per_pulse, period, current_amps_adc * 1e9,
			current_amps_pulse * 1e9);

	if (n > 0 && n < (int) sizeof(buf) - 1) {
		n += append_stats_10(buf + n, sizeof(buf) - n, (double) ts.adc_dose,
		false);
	}
	if (ts.arr_en && n > 0 && n < (int) sizeof(buf) - 32) {
		n += snprintf(buf + n, sizeof(buf) - n, "array (%d): ", k);
		for (int i = 0; i < k && n < (int) sizeof(buf) - 16; i++) {
			n += snprintf(buf + n, sizeof(buf) - n, "%lld ",
					(long long) test_arr[i]);
		}
		n += snprintf(buf + n, sizeof(buf) - n, "\n");
	}
	k = 0;
	print_UART(out_uart, (uint8_t*) buf, n);
}

inline void Read_ADC(void) {
	__disable_irq();
	HAL_StatusTypeDef status = HAL_SPI_Receive(&adc_spi, (uint8_t*) &(ts.data),
			1, 10);
	__enable_irq();
	if (status != HAL_OK) {
		return;
	}
	if (!ts.start)
		return;
	switch (dosimeter_mode) {
	case SYNC_MODE:
		if (ts.start_stop == false) {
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
void dose_parse_data(uint8_t *data) {
	switch (*data) {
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
void tx_processing(void) {
	ts.uart_lock = false;
	HAL_GPIO_WritePin(UART_RE_DE_GPIO_Port, UART_RE_DE_Pin, RESET);
}
