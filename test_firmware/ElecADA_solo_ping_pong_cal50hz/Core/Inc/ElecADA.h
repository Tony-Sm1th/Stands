#ifndef INC_ELECADA_H_
#define INC_ELECADA_H_

#include "common.h"
#include "delay_micros.h"

/* --- Параметры таймера TIM2 и АЦП AD7685 (APB1 Timer Clock = 108 МГц) --- */
#define ADC_TIM_PSC_1MHZ        107U      // Предделитель: 108 МГц / (107 + 1) = 1 МГц (1 тик = 1 мкс)
#define ADC_CNV_PULSE_US        2U        // Длительность низкого уровня CNV=0: фаза выборки t_ACQ >= 1.8 мкс (2 мкс)
#define ADC_FAST_CYCLE_ARR      4U        // ARR для одиночного/быстрого такта: 5 мкс (2 мкс выборка + 3 мкс t_CONV)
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
#define DEFAULT_WIN_SIZE        8U        // Размер скользящего окна по умолчанию
#define STATS_WINDOW_SIZE       10U       // Число выборок для расчёта Mean / P-P / Sigma
#define UART_TX_BUF_SIZE        10000U    // Размер строкового буфера вывода телеметрии
#define TEST_ARR_MAX_LEN        10000U    // Максимальная длина отладочного массива отсчётов
#define RAMP_RESET_GLITCH_THR   (-4096)   // Порог отсечки аномального отрицательного скачка сброса пилы

/* --- Компенсация сетевой помехи 50 Гц --- */
#define MAINS_PERIOD_US         20000U    // Период сети 50 Гц в микросекундах (20 мс)
#define MAINS_BIN_US            20U       // Шаг фазовой сетки (20 мкс на ячейку)
#define MAINS_BINS              (MAINS_PERIOD_US / MAINS_BIN_US) // 1000 ячеек на период 50 Гц
#define MAINS_CAL_MIN_PERIODS   1U        // Минимум периодов калибровки
#define MAINS_CAL_MAX_PERIODS   10U       // Максимум периодов калибровки

/* --- Параметры аналогового тракта по умолчанию --- */
#define DEFAULT_CAPACITOR_PF    100.0f    // Встроенная ёмкость интегратора IVC102U по умолчанию (пФ)
#define DEFAULT_ADC_REF_VOLT    4.5f      // Опорное напряжение АЦП AD7685 по умолчанию (В)
#define DEFAULT_COMP_VOLT       3.5f      // Порог срабатывания компаратора по умолчанию (В)


typedef enum {
	SETTINGS_MODE = 1,
	SYNC_MODE     = 2
} DOSIMETER_MODE;

typedef enum {
	HOLD_ADC = 0,
	RESET_ADC,
	PRE_INT_HOLD_ADC,
	START_INTEGRATING,
	CLOSE_BOTH
} ADC_STATE;

typedef struct {
	/* 1. Конфигурация (задаётся командами по UART) */
	uint8_t  mode;              // 0 = SETTINGS, 1 = SYNC
	uint8_t  rst_mode;          // 0 = отсечка по компаратору, 1 = предиктивная отсечка по АЦП
	uint8_t  win_n;             // Размер скользящего окна (1..32, по умолчанию 8)
	uint32_t adc_period_us;     // Период опроса АЦП в мкс: 0 = макс. скорость, 6..10000 = жёсткий PWM
	int32_t  time_update;       // Период вывода в SETTINGS_MODE (мс)
	uint32_t sync_window_us;    // Окно интегрирования в SYNC_MODE (мкс, 0 = по фронту)
	int64_t  target_dose;       // Целевая доза отсечки (в отсчётах АЦП)
	bool     target_dose_en;    // Разрешение отсечки по целевой дозе
	bool     arr_en;            // Разрешение дампа массива АЦП в UART
	uint8_t  ch_mode;           // 1 = один интегратор (базовый), 2 = два интегратора ("пинг-понг")

	/* 1.1. Калибровка и вычитание сетевой помехи 50 Гц */
	uint8_t  cal_50hz_periods;  // 0 = выкл, 1..10 = число периодов 20 мс для усреднения
	volatile bool cal_50hz_active;   // Идёт процесс снятия профиля помехи
	volatile bool comp_50hz_enabled; // Активно вычитание накопленной таблицы помехи
	uint8_t  cal_saved_mode;    // Исходный режим (0=SETTINGS, 1=SYNC) для автовозврата после калибровки
	uint8_t  cal_saved_ch_mode; // Исходный канальный режим (1 или 2) для автовозврата после калибровки
	bool     cal_was_running;   // Был ли запущен тест до старта калибровки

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

	volatile uint8_t  active_ch;    // Текущий активный интегратор в режиме ch_mode==2 (0 = Ch1, 1 = Ch2)
	volatile uint16_t ch_base[2];   // Стартовые "полки" (пьедесталы) для Ch1 и Ch2
	volatile uint32_t last_sample_cyc; // Метка DWT->CYCCNT предыдущего отсчёта АЦП

	/* 3. Измерения и счётчики дозы */
	volatile uint16_t data;
	volatile uint16_t last_adc;
	volatile int64_t  adc_dose;
	volatile int64_t  last_adc_sec;
	volatile int32_t  temp_adc;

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
int32_t Apply_50Hz_Correction(int32_t raw_delta, uint32_t dt_us);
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
