/*
 * ElecADA.c
 *
 *  Created on: Apr 3, 2026
 *      Author: Tony
 */

#include "ElecADA.h"

//#define SAMPLE

//SMPD API

char buf[10000] = { 0 };
extern float CAPACITOR;
extern float INTEGRATOR_VOLT;
extern float pf;
DOSIMETER_MODE dosimeter_mode = SETTINGS_MODE;

uint8_t SPOT_PRINT = 10;
uint64_t dose_remainder = 0;
uint16_t MAX_ADC = 65535;
uint16_t adc_buf[4];

ADC_STATE adc_state = RESET_ADC;
Timers_t tim = { 0 };
Testing_t ts = { .time_update = 1000, .first_entry = true,.start = false };

extern DMA_HandleTypeDef hdma_usart3_tx;
void Start_Comparator() {
	//HAL_TIM_Base_Start(&pulse_cnt);
	//HAL_GPIO_WritePin(L_ERROR_GPIO_Port, L_ERROR_Pin,RESET);

	 // 1. Очищаем ОБА флага: и флаг триггера, и флаг первого канала (TI1FP1)
	    __HAL_TIM_CLEAR_FLAG(&pulse_cnt, TIM_FLAG_TRIGGER);

	    // 2. Очищаем очередь в контроллере прерываний NVIC
	    HAL_NVIC_ClearPendingIRQ(pulse_timer_IRQ);

	    // 3. Включаем прерывание триггера
	    __HAL_TIM_ENABLE_IT(&pulse_cnt, TIM_IT_TRIGGER);
}

void Stop_Comparator() {
	//HAL_GPIO_WritePin(L_ERROR_GPIO_Port, L_ERROR_Pin,SET);


	// 1. Выключаем прерывание триггера и останавливаем счетчик TIM5
	__HAL_TIM_DISABLE_IT(&pulse_cnt, TIM_IT_TRIGGER);
}


void Start_Integrator_Processing() {
//	Set_ADC_switches(HOLD_ADC);
//	delay_us(10);
//	Set_ADC_switches(RESET_ADC);
//	delay_us(10);

Set_ADC_switches(PRE_INT_HOLD_ADC);
delay_us(1);
Start_ADC();
Start_Comparator();
delay_us(3);
Set_ADC_switches(START_INTEGRATING);


}

void Stop_Integrator_Processing() {
Stop_Comparator();
Set_ADC_switches(HOLD_ADC);
Start_ADC();
delay_us(6);
Set_ADC_switches(RESET_ADC);
}

void Set_ADC_switches(ADC_STATE state) {
switch (state) {
case HOLD_ADC:
	HAL_GPIO_WritePin(MCU1_S2_GPIO_Port, MCU1_S2_Pin, GPIO_PIN_SET);
	HAL_GPIO_WritePin(MCU1_S1_GPIO_Port, MCU1_S1_Pin, GPIO_PIN_SET);
	//delay_us(10);
	break;
case RESET_ADC:
	HAL_GPIO_WritePin(MCU1_S2_GPIO_Port, MCU1_S2_Pin, GPIO_PIN_SET);
	HAL_GPIO_WritePin(MCU1_S1_GPIO_Port, MCU1_S1_Pin, GPIO_PIN_RESET);
	//delay_us(10);
	break;
case PRE_INT_HOLD_ADC:
	HAL_GPIO_WritePin(MCU1_S2_GPIO_Port, MCU1_S2_Pin, GPIO_PIN_SET);
	HAL_GPIO_WritePin(MCU1_S1_GPIO_Port, MCU1_S1_Pin, GPIO_PIN_SET);
	break;
case START_INTEGRATING:
	HAL_GPIO_WritePin(MCU1_S2_GPIO_Port, MCU1_S2_Pin, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(MCU1_S1_GPIO_Port, MCU1_S1_Pin, GPIO_PIN_SET);
	break;
case CLOSE_BOTH:
	HAL_GPIO_WritePin(MCU1_S2_GPIO_Port, MCU1_S2_Pin, GPIO_PIN_RESET);
	HAL_GPIO_WritePin(MCU1_S1_GPIO_Port, MCU1_S1_Pin, GPIO_PIN_RESET);
	break;
default:
	HAL_GPIO_WritePin(MCU1_S2_GPIO_Port, MCU1_S2_Pin, GPIO_PIN_SET);
	HAL_GPIO_WritePin(MCU1_S1_GPIO_Port, MCU1_S1_Pin, GPIO_PIN_RESET);
	break;
}
}

void Reset_Integrator(){
//	ts.start = false;
	Stop_Comparator();
//	Stop_ADC();
	Set_ADC_switches(RESET_ADC);
}
void Start_ADC(void) {
	HAL_GPIO_WritePin(L_ERROR_GPIO_Port, L_ERROR_Pin,SET);
/* 1. Останавливаем таймер и сбрасываем счётчик */
adc_tim->CR1 &= ~TIM_CR1_CEN;
adc_tim->CNT = 0;

/* 2. Гарантируем, что выход канала 1 включён */
adc_tim->CCER |= TIM_CCER_CC1E;

/* 3. Сбрасываем флаг прерывания и разрешаем прерывание по переполнению */
adc_tim->SR = ~TIM_SR_UIF;
adc_tim->DIER |= TIM_DIER_UIE;

/* 4. Запускаем счётчик (в режиме OPM он сам остановится на ARR) */
adc_tim->CR1 |= TIM_CR1_CEN;
}

void Stop_ADC() {
HAL_TIM_Base_Stop_IT(&adc_timer);
HAL_TIM_PWM_Stop_IT(&adc_timer, adc_channel);
}

//#define ADC_BUFFER_SIZE 100

void dose_parse_data(uint8_t *data) {
switch (*data) {
case 1:
	dosimeter_mode = SYNC_MODE;
	ts.sync_latch_low = false;
	break;
case 0:
	//Stop_ADC();
	dosimeter_mode = SETTINGS_MODE;
	ts.sync_latch_high = false;
	//Start_ADC();
	break;
}
}
//static void calc_current(uint32_t time){
//
//}
static void send_data_test() {

uint32_t pulses_sec = ts.pulses - ts.last_pulses_sec;
int64_t adc_sec = (int64_t) ts.adc_dose - ts.last_adc_sec;

ts.last_pulses_sec = ts.pulses;
ts.last_adc_sec = (int64_t) ts.adc_dose;

// adc/pulse — главное число: должно быть ≈ MAX_ADC
int64_t adc_per_pulse = (pulses_sec > 0) ? (adc_sec / (int64_t) pulses_sec) : 0;

// остаток пилы от mix_dose — для оценки шума АЦП
uint32_t mix_rem = (uint32_t) (ts.mix_dose % MAX_ADC);
double charge_per_pulse = CAPACITOR * 1e-12f * INTEGRATOR_VOLT;
double current_amps_pulse = pulses_sec * charge_per_pulse;
double current_nA_pulse = current_amps_pulse * 1e9f;

double current_amps_adc = adc_sec / (double) MAX_ADC * charge_per_pulse;
double current_nA_adc = current_amps_adc * 1e9f;

int n = snprintf(buf, sizeof(buf), "[%lu]\n"
		"          %-15s %-10s\n"
		"adose     %-15llu %-15.3f\n"
		"pdose     %-15llu %-15.3f\n"
		"mdose     %-15llu %-15.3f\n"
		"\n"
		"pulses/sec  %lu\n"
		"adc/sec     %lld\n"
		"adc/pulse   %lld\n"
		"mix_rem     %lu\n\n"
		"acurrent     %f nA\n"
		"pcurrent     %f nA\n"
		"\n", ts.cnt++, "parrots", "pulses", ts.adc_dose,
		(double) ts.adc_dose / (double) MAX_ADC, ts.temp_dose,
		(double) ts.temp_dose / (double) MAX_ADC, ts.mix_dose,
		(double) ts.mix_dose / (double) MAX_ADC, pulses_sec,
		(long long) adc_sec, (long long) adc_per_pulse, mix_rem, current_nA_adc,
		current_nA_pulse);

print_UART(out_uart, (uint8_t*) buf, n);
}

static void send_data_sync() {
int64_t adc_per_pulse =
		(ts.pulse_dose > 0) ? (ts.adc_dose / (int64_t) ts.pulse_dose) : 0;

static int64_t prev_adc = 0;
double dev_percent = 0.0;

// Защита от деления на ноль при самом первом вызове функции
if (prev_adc != 0) {
	dev_percent = ((double) ((int64_t) ts.adc_dose - prev_adc)
			/ (double) prev_adc) * 100.0;
}

uint32_t period = Processing_Timer(false, &tim.spot);
double charge_per_pulse = CAPACITOR * 1e-12f * INTEGRATOR_VOLT;
double current_amps_pulse = ts.pulse_dose * charge_per_pulse;
double current_nA_pulse = current_amps_pulse / (((double) period) * 1e-6f);
double current_amps_adc = ts.adc_dose / (double) MAX_ADC * charge_per_pulse;
double current_nA_adc = current_amps_adc / ((double) period * 1e-6f);
int n = snprintf(buf, sizeof(buf),
		"[%lu]\n"
				"          %-15s %-10s\n"
				"adose     %-15llu %-15.3f\n"
				"pdose     %-15.3f %-15lld\n" // Исправлены спецификаторы под ваши типы данных
				"\n"
				"dev       %.2f%%\n"// Вывод процентов (%% печатает один знак %)
				"adc/pulse %lld\n\n"
				"impulse time %lu us\n"
				"acurrent     %.3f nA\n"
				"pcurrent     %.3f nA\n"
				"\n", ts.cnt++, "parrots", "pulses",
		(unsigned long long) ts.adc_dose,
		(double) ts.adc_dose / (double) MAX_ADC,
		(double) ts.pulse_dose * (double) MAX_ADC, (long long) ts.pulse_dose,
		dev_percent, (long long) adc_per_pulse, period, current_nA_adc * 1e9,
		current_nA_pulse * 1e9);

print_UART(out_uart, (uint8_t*) buf, n);
prev_adc = ts.adc_dose;
}

inline void Read_ADC() {
//	HAL_GPIO_WritePin(L_ERROR_GPIO_Port, L_ERROR_Pin,SET);
//	HAL_GPIO_WritePin(L_ERROR_GPIO_Port, L_ERROR_Pin,RESET);
if (HAL_SPI_Receive(&adc_spi, (uint8_t*) &(ts.data), 1, 1000) != HAL_OK) {
	printf("Error\n");
	return;
}

if (ts.start) {
	switch (dosimeter_mode) {
	case SYNC_MODE:
		if (ts.start_stop == false) {
			//HAL_IWDG_Refresh(&watch_dog_reset);
			//HAL_GPIO_WritePin(L_ERROR_GPIO_Port, L_ERROR_Pin, SET);
			if (ts.sync_latch_low == true) {
				if (ts.first_entry) {
					ts.last_adc = 0;
					__HAL_TIM_SET_COUNTER(&pulse_cnt, 0);
					ts.adc_dose = 0;
					ts.pulse_dose = 0;
					ts.last_pulses = 0;
					ts.first_entry = false;
					return;
				}
				ts.sync_latch_low = false;
			}

			Process_ADC_data_sync(ts.data);
		} else {
			if (ts.sync_latch_high) {
				send_data_sync();
				ts.last_adc = 0;
				ts.sync_latch_high = false;
				ts.first_entry = true;
			}
		}
		break;
	case SETTINGS_MODE:
		//HAL_IWDG_Refresh(&watch_dog_reset);
		Process_ADC_data_for_settings(ts.data);
		//HAL_GPIO_TogglePin(L_ERROR_GPIO_Port, L_ERROR_Pin);
		//Start_ADC();
		//Reset_counters();
		break;
	default:
		break;

	}
}
}

void _switches() {

HAL_GPIO_WritePin(MCU2_S1_GPIO_Port, MCU2_S1_Pin, SET);
delay_us(10);
HAL_GPIO_WritePin(MCU2_S2_GPIO_Port, MCU2_S2_Pin, RESET);
delay_us(10);
HAL_GPIO_WritePin(MCU2_S2_GPIO_Port, MCU2_S2_Pin, SET);

}

void tx_processing() {
switch (dosimeter_mode) {
case SETTINGS_MODE:
	break;
case SYNC_MODE:
	ts.uart_lock = false;
	break;
default:
	break;
}
HAL_GPIO_WritePin(UART_RE_DE_GPIO_Port, UART_RE_DE_Pin, RESET);
}

void Process_ADC_data_sync(uint16_t data) {
ts.pulses = __HAL_TIM_GET_COUNTER(&pulse_cnt);
uint32_t delta_pulses = ts.pulses - ts.last_pulses;

ts.last_pulses = ts.pulses;

int32_t delta_adc = 0;

delta_adc = (int32_t) data - (int32_t) ts.last_adc;
ts.adc_dose += (int64_t) delta_adc;

ts.last_adc = data;
// эталон по импульсам
ts.pulse_dose = ts.pulses;

ts.temp_pulses = delta_pulses;
ts.temp_adc = delta_adc;
if(ts.comparator_triggered == true){
	ts.last_adc = 0;
}

}

void Process_ADC_data_for_settings(uint16_t data) {
ts.pulses = __HAL_TIM_GET_COUNTER(&pulse_cnt);

ts.last_pulses = ts.pulses;
int32_t delta_adc = 0;


delta_adc = (int32_t) data - (int32_t) ts.last_adc;

ts.adc_dose += delta_adc;
// эталон по импульсам
ts.temp_dose = (uint64_t) ts.pulses * MAX_ADC;
ts.pulse_dose = ts.pulses;
// mix
ts.mix_dose = ts.temp_dose + data;

ts.last_adc = data;

// эталон по импульсам
ts.temp_dose = (uint64_t) ts.pulses * MAX_ADC;
ts.pulse_dose = ts.pulses;
// mix
ts.mix_dose = ts.temp_dose + data;
if (dosimeter_mode == SETTINGS_MODE && ts.first_entry == true) {
	if ((HAL_GetTick() - ts.start_tick) >= ts.time_update) {
		send_data_test();
		ts.start_tick = HAL_GetTick();
	}
}
if(ts.comparator_triggered == true){
	ts.last_adc = 0;
}
}

void Process_ADC_data_for_test(uint16_t data) {
ts.pulses = __HAL_TIM_GET_COUNTER(&pulse_cnt);
uint32_t delta_pulses = ts.pulses - ts.last_pulses;

ts.last_pulses = ts.pulses;

int32_t delta_adc = 0;

if (delta_pulses > 0) {
	// импульс был — считаем путь через сброс (если data <= last)
	// или через сброс + рост (если data > last)
	delta_adc = (int32_t) delta_pulses * (int32_t) MAX_ADC
			- (int32_t) ts.last_adc + (int32_t) data;
	// ↑ это работает в ОБОИХ случаях, если импульс ровно один
	//   (при data > last путь = MAX - last + data, всё верно)
} else {
	// импульса не было — либо нормальный рост, либо шум
	if (data >= ts.last_adc) {
		delta_adc = (int32_t) data - (int32_t) ts.last_adc;
	} else {
		//delta_adc = 0;   // падение без импульса = шум
		delta_adc = (int32_t) data - (int32_t) ts.last_adc;
	}
}

ts.adc_dose += delta_adc;
// эталон по импульсам
ts.temp_dose = (uint64_t) ts.pulses * MAX_ADC;
ts.pulse_dose = ts.pulses;
// mix
ts.mix_dose = ts.temp_dose + data;

ts.last_adc = data;
if (dosimeter_mode == SETTINGS_MODE) {
	if ((HAL_GetTick() - ts.start_tick) >= ts.time_update) {
		send_data_test();
		ts.start_tick = HAL_GetTick();
	}
}
}

