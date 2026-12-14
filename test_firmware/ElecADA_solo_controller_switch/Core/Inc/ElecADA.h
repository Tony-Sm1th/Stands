/*
 * ElecADA.h
 *
 *  Created on: Apr 3, 2026
 *      Author: Tony
 */

#ifndef INC_ELECADA_H_
#define INC_ELECADA_H_

#include "common.h"
#include "delay_micros.h"


typedef struct {
	volatile bool start;
	volatile int64_t adc_dose;
	volatile uint16_t data;
	volatile uint32_t pulse_dose;
	volatile uint64_t mix_dose;
	volatile int64_t last_adc_dose;
	volatile uint32_t start_tick;
	volatile uint32_t cnt;
	volatile uint32_t last_pulses_sec;
	volatile int64_t  last_adc_sec;
	volatile int32_t time_update;

	volatile uint32_t temp_pulses;
	volatile int32_t temp_adc;
	volatile uint32_t pulses;
	volatile uint32_t last_pulses;
	volatile uint16_t last_adc;
	volatile uint64_t temp_dose;
	volatile bool first_entry;
	volatile bool adc_ready;
	volatile bool uart_lock;
	bool start_stop;
	bool sync_latch_low;
	bool sync_latch_high;
	uint8_t mode;

	bool stop_sync;

	bool comparator_triggered;
}Testing_t;

typedef struct {
	volatile uint32_t pulse;   // Для периода импульсов
	volatile uint32_t spot;    // Для времени спота
} Timers_t;

typedef enum {
	SETTINGS_MODE = 1,
	SYNC_MODE = 2
} DOSIMETER_MODE;

extern uint16_t MAX_ADC;

void Read_ADC();
typedef enum {
	HOLD_ADC = 0,
	RESET_ADC,
	PRE_INT_HOLD_ADC,
	START_INTEGRATING,
	CLOSE_BOTH
} ADC_STATE;


void Start_ADC();
void Start_Integrator_Processing();
void Stop_Integrator_Processing();
void Reset_Integrator();
void Set_ADC_switches(ADC_STATE state);
void Start_Comparator();
void Stop_Comparator();
void Process_ADC_data_for_test(uint16_t data);
void Process_ADC_data_for_sync(uint16_t data);

void Send_data_sync();
void Process_ADC_data_sync(uint16_t data);
void Process_ADC_data_for_settings(uint16_t data);
void tx_processing();
void dose_parse_data(uint8_t *data);
///

#endif /* INC_ELECADA_H_ */
