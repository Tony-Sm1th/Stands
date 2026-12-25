#ifndef INC_ELECADA_H_
#define INC_ELECADA_H_

#include "common.h"
#include "delay_micros.h"

#define MAX_WIN_SIZE 32
#define MAX_NOISE_SAMPLES 4096 // До 4096 точек на 20 мс (мин. период 5 мкс)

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
	int32_t  time_update;       // Период вывода в SETTINGS_MODE (мс)
	uint32_t sync_window_us;    // Окно интегрирования в SYNC_MODE (мкс, 0 = по фронту)
	int64_t  target_dose;       // Целевая доза отсечки (в отсчётах АЦП)
	bool     target_dose_en;    // Разрешение отсечки по целевой дозе
	bool     arr_en;            // Разрешение дампа массива АЦП в UART
	
	uint8_t  ch_mode;           // 1 = один интегратор (базовый), 2 = два интегратора ("пинг-понг")

	uint32_t adc_period;        // 0 = макс. быстрый One-Pulse, >=5 = период АЦП в мкс (PWM)
	uint8_t  cal_50hz_periods;  // 0 = выкл, 1..10 = число периодов 20 мс для калибровки 50 Гц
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

	volatile bool     noise_cal_active; // Идёт процесс записи профиля 50 Гц
	volatile bool     noise_sub_en;     // Профиль записан, вычитание 50 Гц активно
	volatile uint16_t noise_len;        // Число точек в одном периоде 20 мс (20000 / adc_period)
	volatile uint16_t noise_idx;        // Текущий фазовый указатель (0 .. noise_len - 1)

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

/* --- Слой 3: Обработка данных и скользящее окно --- */
void Read_ADC(void);
void Process_ADC_data_sync(uint16_t data);
void Process_ADC_data_for_settings(uint16_t data);
void Reset_Moving_Window(void);

void Start_50Hz_Calibration(uint8_t periods);
void Stop_50Hz_Calibration(void);
void Tick_50Hz_Phase(void);

/* --- Слой 4: Статистика, телеметрия и протокол --- */
void Reset_Stats(void);
void send_data_test(void);
void send_data_sync(void);
void tx_processing(void);
void dose_parse_data(uint8_t *data);

#endif /* INC_ELECADA_H_ */
