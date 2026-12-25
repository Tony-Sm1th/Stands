#ifndef INC_ELECADA_H_
#define INC_ELECADA_H_

#include "common.h"
#include "delay_micros.h"
#include "utils.h"
//#define UTILS_IMPLEMENTATION

/* --- Параметры таймера TIM2 и АЦП AD7685 (APB1 Timer Clock = 108 МГц) --- */
#define ADC_TIM_PSC_1MHZ        107U      // Предделитель: 108 МГц / (107 + 1) = 1 МГц (1 тик = 1 мкс)
#define ADC_CNV_PULSE_US        3U        // Длительность низкого уровня CNV=0: фаза выборки t_ACQ >= 1.8 мкс (2 мкс)
#define ADC_FAST_CYCLE_ARR      5U        // ARR для одиночного/быстрого такта: 5 мкс (2 мкс выборка + 3 мкс t_CONV)
#define ADC_MIN_PERIOD_US       6U        // Минимальный период жёсткого PWM-режима (мкс)
#define ADC_MAX_PERIOD_US       10000U    // Максимальный период жёсткого PWM-режима (мкс)
#define ADC_SPI_TIMEOUT_MS      10U       // Таймаут блокирующего чтения по SPI1 (мс)
#define ADC_DEFAULT_MAX_CODE    65535U    // Полная шкала 16-битного АЦП (2^16 - 1)

/* --- Тайминги коммутации ключей IVC102U и мультиплексора DG419DJ (мкс) --- */
#define INT_RESET_TIME_US       4U        // Время разряда интегрирующего конденсатора (S2 замкнут)
#define INT_PRE_HOLD_TIME_US    2U        // Время выдержки в PRE_INT_HOLD до замера пьедестала
#define INT_PEAK_SETTLE_US      2U        // Время установления выходного буфера после перевода в HOLD_ADC
#define MUX_SWITCH_SETTLE_US    1U        // Время переключения мультиплексора DG419DJ
#define INT_STOP_HOLD_US        6U        // Выдержка в HOLD при штатной остановке

/* --- Скользящее окно, буферы телеметрии и защита от скачков сброса --- */
#define MAX_WIN_SIZE            32U       // Максимальный размер скользящего окна
#define DEFAULT_TIME_UPDATE_MS	1000u	  // Период вывода в SETTINGS_MODE по умолчанию (мс)
#define DEFAULT_WIN_SIZE        8U        // Размер скользящего окна по умолчанию
#define STATS_WINDOW_SIZE       10U       // Число выборок для расчёта Mean / P-P / Sigma
#define UART_TX_BUF_SIZE        10000U    // Размер строкового буфера вывода телеметрии
#define TEST_ARR_MAX_LEN        50000U    // Максимальная длина отладочного массива отсчётов
#define RAMP_RESET_GLITCH_THR   (-4096)   // Порог отсечки аномального отрицательного скачка сброса пилы

/* --- Компенсация периодической помехи (по умолчанию 50 Гц = 20000 мкс) --- */
#define MAINS_DEFAULT_PERIOD_US 20000U    // Период сети 50.00 Гц по умолчанию (мкс)
#define MAINS_MIN_PERIOD_US     5000U     // Минимальный период калибровки (200 Гц)
#define MAINS_MAX_PERIOD_US     50000U    // Максимальный период калибровки (20 Гц)
#define MAINS_BINS              1000U     // Число ячеек фазовой сетки на один период помехи
#define MAINS_CAL_SETTLE_US     200.0f    // Игнорировать первые 200 мкс после замыкания ключа S1 при калибровке
#define MAINS_CAL_MIN_PERIODS   1U        // Минимум периодов калибровки
#define MAINS_CAL_MAX_PERIODS   10U       // Максимум периодов калибровки

#define MAINS_CAL_MIN_STEP_US       10.0f     // Минимальная длительность шага для записи в калибровку (мкс)
#define MAINS_REF_CAP_PF            10.0f     // Опорная ёмкость для масштабирования порогов калибровки (10 пФ)
#define MAINS_DET_EMA_PREV          0.7f      // Вес предыдущего значения в ЭМА-фильтре детектора частоты
#define MAINS_DET_EMA_CURR          0.3f      // Вес текущего значения в ЭМА-фильтре детектора частоты
#define MAINS_DET_REF_RISE_10PF     2.0f      // Порог переднего фронта волны для 10 пФ (отсчёты/мкс)
#define MAINS_DET_REF_FALL_10PF     (-1.0f)   // Порог гистерезиса спада волны для 10 пФ (отсчёты/мкс)
#define MAINS_DET_MIN_RISE_RATE     0.35f     // Мин. порог фронта по шуму АЦП (не опускаться ниже 0.35/мкс)
#define MAINS_DET_MIN_FALL_RATE     (-0.25f)  // Мин. порог спада по шуму АЦП (не подниматься выше -0.25/мкс)
#define MAINS_CAL_MAX_RATE_10PF     15.0f     // Отсечка одиночных выбросов ключа/сброса для 10 пФ (отсчёты/мкс)
#define MAINS_CAL_MIN_SPAN_10PF     7000.0f  // Мин. размах волны в 1-м периоде для 10 пФ (попугаи АЦП)
#define MAINS_CAL_START_RATE_10PF   0.45f    // Скорость начала подъёма для захвата старта для 10 пФ (отсчёты/мкс)
#define MAINS_CAL_MIN_START_DELTA   2         // Мин. порог старта в попугаях (защита от шума АЦП на больших ёмкостях)
#define MAINS_CAL_VALLEY_MAX_DELTA  2         // Порог подтверждения полки/спада перед взводом старта (попугаи)
#define MAINS_DET_MIN_PERIOD_US     16500U    // Минимальный период между фронтами 12 мс
#define MAINS_CAL_WAIT_TIMEOUT_US   25000U    // Макс. ожидание начала спада волны перед принудительным стартом (мкс)



#define US_PER_SECOND_F             1000000.0f // Число микросекунд в одной секунде
#define UART_LINE_MARGIN            64        // Запас места в буфере UART перед добавлением строки заголовка
#define UART_ITEM_MARGIN            16        // Запас места в буфере UART перед добавлением очередного числа

/* --- Параметры аналогового тракта по умолчанию --- */
#define DEFAULT_CAPACITOR_PF    100.0f    // Встроенная ёмкость интегратора IVC102U по умолчанию (пФ)
#define DEFAULT_ADC_REF_VOLT    4.5f      // Опорное напряжение АЦП AD7685 по умолчанию (В)
#define DEFAULT_COMP_VOLT       3.5f      // Порог срабатывания компаратора по умолчанию (В)

typedef enum {
	SETTINGS_MODE = 1, SYNC_MODE = 2
} DOSIMETER_MODE;

typedef enum {
	HOLD_ADC = 0, RESET_ADC, PRE_INT_HOLD_ADC, START_INTEGRATING, CLOSE_BOTH
} ADC_STATE;

/* Режим измерительного окна (test_m:<0|1>) */
typedef enum {
	TEST_MODE_SETTINGS = 0, // Непрерывное периодическое измерение
	TEST_MODE_SYNC = 1  // Импульсный режим по внешнему синхросигналу
} TEST_MODE_t;

/* Канальный режим интегратора (ch_mode:<1|2>) */
typedef enum {
	CH_MODE_SINGLE = 1, // Один интегратор (Канал 1)
	CH_MODE_PING_PONG = 2  // Два интегратора по очереди без мёртвого времени
} CH_MODE_t;

/* Способ сброса пилы (rst_mode:<0|1>) */
typedef enum {
	RST_MODE_COMPARATOR = 0, // По аппаратному триггеру компаратора (TIM5)
	RST_MODE_ADC_PRED = 1  // Предиктивная отсечка по скользящему среднему АЦП
} RST_MODE_t;


typedef struct {
	/* 1. Конфигурация (задаётся командами по UART) */
	TEST_MODE_t mode;              // 0 = SETTINGS, 1 = SYNC
	RST_MODE_t rst_mode; // 0 = отсечка по компаратору, 1 = предиктивная отсечка по АЦП
	uint8_t win_n;            // Размер скользящего окна (1..32, по умолчанию 8)
	uint32_t adc_period_us; // Период опроса АЦП в мкс: 0 = макс. скорость, 6..10000 = жёсткий PWM
	int32_t time_update;       // Период вывода в SETTINGS_MODE (мс)
	uint32_t sync_window_us; // Окно интегрирования в SYNC_MODE (мкс, 0 = по фронту)
	int64_t target_dose;       // Целевая доза отсечки (в отсчётах АЦП)
	bool target_dose_en;    // Разрешение отсечки по целевой дозе
	bool arr_en;            // Разрешение дампа массива АЦП в UART
	CH_MODE_t ch_mode; // 1 = один интегратор (базовый), 2 = два интегратора ("пинг-понг")

	/* 1.1. Калибровка и вычитание периодической помехи (50 Гц или стендовой) */
	uint32_t mains_period_us; // Период подавляемой помехи в мкс (по умолчанию 20000 мкс = 50 Гц)
	uint8_t cal_50hz_periods; // 0 = выкл, 1..10 = число периодов для усреднения
	volatile bool cal_50hz_active;   // Идёт процесс снятия профиля помехи
	volatile bool comp_50hz_enabled; // Активно вычитание накопленной таблицы помехи
	uint8_t cal_saved_mode; // Исходный режим (0=SETTINGS, 1=SYNC) для автовозврата
	uint8_t cal_saved_ch_mode; // Исходный канальный режим (1 или 2) для автовозврата
	bool cal_was_running;   // Был ли запущен тест до старта калибровки

	/* 2. Состояние процесса (флаги автомата состояний) */
	volatile bool start;
	volatile bool sync_window_active;
	volatile bool stop_sync;
	volatile bool target_reached;
	volatile bool is_pre_int_measure;
	volatile bool adc_ready;
	volatile bool uart_lock;
	volatile bool first_entry;
	volatile bool comparator_triggered;
	bool start_stop;
	bool sync_latch_low;
	bool sync_latch_high;

	volatile uint8_t active_ch; // Текущий активный интегратор в режиме ch_mode==2 (0 = Ch1, 1 = Ch2)
	volatile uint16_t ch_base[2]; // Стартовые "полки" (пьедесталы) для Ch1 и Ch2
	volatile uint32_t last_sample_cyc; // Метка DWT->CYCCNT предыдущего отсчёта АЦП

	volatile uint32_t int_start_cyc; // Метка DWT->CYCCNT замыкания входного ключа S1

	/* 3. Измерения и счётчики дозы */
	volatile uint16_t data;
	volatile uint16_t last_adc;
	volatile int64_t adc_dose;
	volatile int64_t last_adc_sec;
	volatile int32_t temp_adc;

	volatile uint32_t pulses;
	volatile uint32_t last_pulses;
	volatile uint32_t last_pulses_sec;
	volatile uint32_t pulse_dose;
	volatile uint32_t temp_pulses;
	volatile uint64_t temp_dose;
	volatile uint64_t mix_dose;

	volatile uint32_t start_tick;
	volatile uint32_t cnt;
} Testing_t;

typedef struct {
	volatile uint32_t pulse;
	volatile uint32_t spot;
	volatile uint32_t cal_period;
} Timers_t;

extern DOSIMETER_MODE dosimeter_mode;
extern uint16_t MAX_ADC;
extern Testing_t ts;
extern Timers_t tim;

/* --- Слой 1: Управление аппаратурой (ключи, АЦП, компаратор) --- */
void Set_ADC_switches(ADC_STATE state);
void Start_ADC(void);
void Stop_ADC(void);
void Abort_ADC_Cycle(void);
uint16_t Measure_ADC_Immediate(void);
void Start_Comparator(void);
void Stop_Comparator(void);
void Set_Channel_State(uint8_t ch, ADC_STATE state);

/* --- Слой 2: Управление циклом интегрирования --- */
void Start_Integrator_Processing(void);
void Stop_Integrator_Processing(void);
void Reset_Integrator(void);
uint16_t Restart_Ramp_Cycle(bool measure_peak);

/* --- Слой 3: Обработка данных, фаза 50 Гц и скользящее окно --- */
void Update_50Hz_Phase_Background(void);
void Start_50Hz_Calibration(uint8_t periods);
void Stop_50Hz_Compensation(void);
void Process_50Hz_Calibration_Loop(void);
int32_t Apply_50Hz_Correction(int32_t raw_delta, float dt_us);
void Read_ADC(void);
void Process_ADC_data_sync(uint16_t data);
void Process_ADC_data_for_settings(uint16_t data);
void Reset_Moving_Window(void);

/* --- Слой 4: Статистика, телеметрия и протокол --- */
void Reset_Stats(void);
void send_data_test(void);
void send_data_sync(void);
void tx_processing(void);
void dose_parse_data(uint8_t *data);

#endif /* INC_ELECADA_H_ */
