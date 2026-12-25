/*
 * USART_cmd.c
 *
 *  Created on: Sep 21, 2024
 *      Author: Tony
 */
#include "USART_cmd.h"

/* ========================================================================== */
/*                       ГЛОБАЛЬНЫЕ ПЕРЕМЕННЫЕ И НАСТРОЙКИ                    */
/* ========================================================================== */
char str[100];

float CAPACITOR = DEFAULT_CAPACITOR_PF;
float INTEGRATOR_ADC_VOLT = DEFAULT_ADC_REF_VOLT;
float INTEGRATOR_COMP_VOLT = DEFAULT_COMP_VOLT;

USART_prop_ptr usartprop;
UART_HandleTypeDef *uart;
void (*parse_func)(void*);

/* ========================================================================== */
/*                 СЛОЙ 1: ТРАНСПОРТ UART, DMA И УТИЛИТЫ                      */
/* ========================================================================== */

void USART_net_init(UART_HandleTypeDef *huart) {
	usartprop.usart_buf[0] = 0;
	usartprop.usart_cnt = 0;
	uart = huart;
}

void USART_set_parse_func(void (*func)(void*)) {
	parse_func = func;
}

void USART_cmd_RxCpltCallback(void) {
	uint8_t b = str[0];

	if (usartprop.usart_cnt >= BUFFER_SIZE - 1) {
		usartprop.usart_cnt = 0;
		HAL_UART_Receive_IT(uart, (uint8_t*) str, 1);
		return;
	}

	usartprop.usart_buf[usartprop.usart_cnt] = b;
	if (b == '\n') {
		usartprop.usart_buf[usartprop.usart_cnt + 1] = 0;
		if (parse_func != NULL) {
			parse_func((char*) usartprop.usart_buf);
		}
		usartprop.usart_cnt = 0;
		HAL_UART_Receive_IT(uart, (uint8_t*) str, 1);
		return;
	}

	usartprop.usart_cnt++;
	HAL_UART_Receive_IT(uart, (uint8_t*) str, 1);
}

void print_UART(UART_HandleTypeDef *p_uart, const uint8_t *buf, size_t len) {
	if (len == 0 || buf == NULL)
		return;

	uint32_t timeout = HAL_GetTick();
	while (p_uart->gState != HAL_UART_STATE_READY) {
		if ((HAL_GetTick() - timeout) > UART_ABORT_TIMEOUT_MS) {
			HAL_UART_AbortTransmit(p_uart);
			ts.uart_lock = false;
			break;
		}
	}
	HAL_GPIO_WritePin(UART_RE_DE_GPIO_Port, UART_RE_DE_Pin, SET);
	HAL_UART_Transmit_DMA(p_uart, (uint8_t*) buf, (uint16_t) len);
}

void USART_serial_log(uint8_t *data, uint16_t len, uint8_t direction,
bool format) {
	if (direction == 1) {
		printf("[%ldms][IN] ", HAL_GetTick());
	} else if (direction == 0) {
		printf("[%ldms][OUT] ", HAL_GetTick());
	}

	if (format) {
		for (int i = 0; i < len; i++) {
			printf("%02X ", data[i]);
		}
	} else {
		printf("%s", data);
	}
	printf("\n");
}

void atoh(char *ascii_ptr, char *hex_ptr, int len) {
	printf("[ECHO_atoh] ");
	for (int i = 0; i < (len / 2); i++) {
		if (ascii_ptr[i * 2] == '\n' || ascii_ptr[i * 2] == '\r'
				|| ascii_ptr[i * 2 + 1] == '\n'
				|| ascii_ptr[i * 2 + 1] == '\r') {
			continue;
		}
		*(hex_ptr + i) =
				(*(ascii_ptr + (2 * i)) <= '9') ?
						((*(ascii_ptr + (2 * i)) - '0') * 16) :
						(((*(ascii_ptr + (2 * i)) - 'A') + 10) << 4);
		*(hex_ptr + i) |=
				(*(ascii_ptr + (2 * i) + 1) <= '9') ?
						(*(ascii_ptr + (2 * i) + 1) - '0') :
						(*(ascii_ptr + (2 * i) + 1) - 'A' + 10);
		printf("0x%02x ", *(hex_ptr + i));
	}
	printf("\n\n");
}

/* ========================================================================== */
/*             СЛОЙ 2: ЗАПУСК / ОСТАНОВКА ТЕСТА И СПРАВКА                     */
/* ========================================================================== */

static void handle_test_command(char state_char) {
	if (state_char == '1') {
		printf("Start test\n");
		MAX_ADC = ADC_DEFAULT_MAX_CODE;

		Reset_Moving_Window();
		Reset_Integrator();
		Reset_Stats();

		ts.adc_dose = 0;
		ts.pulse_dose = 0;
		ts.mix_dose = 0;
		ts.pulses = 0;
		ts.last_pulses = 0;
		ts.last_adc = 0;
		ts.last_pulses_sec = 0;
		ts.last_adc_sec = 0;
		ts.comparator_triggered = false;
		ts.stop_sync = false;
		ts.adc_ready = false;
		ts.target_reached = false;
		ts.first_entry = true;
		__HAL_TIM_SET_COUNTER(&pulse_cnt, 0);

		ts.start = true;
		ts.start_tick = HAL_GetTick();

		if (ts.mode == TEST_MODE_SETTINGS) {
			Start_Integrator_Processing();
		} else {
			ts.sync_window_active = false;
			__HAL_GPIO_EXTI_CLEAR_IT(L_START_STOP_Pin);
			HAL_NVIC_ClearPendingIRQ(Start_Stop_IRQ);
			HAL_NVIC_EnableIRQ(Start_Stop_IRQ);
		}
	} else {
		HAL_NVIC_DisableIRQ(Start_Stop_IRQ);
		Reset_Integrator();
		Reset_Stats();
		Reset_Moving_Window();
		ts.start = false;

		/* Сохраняем пользовательские настройки перед обнулением структуры */
		uint8_t saved_mode = ts.cal_50hz_active ? ts.cal_saved_mode : ts.mode;
		uint8_t saved_ch_mode =
				ts.cal_50hz_active ? ts.cal_saved_ch_mode : ts.ch_mode;

		uint8_t saved_rst_mode = ts.rst_mode;
		uint8_t saved_win_n = ts.win_n;
		uint32_t saved_adc_period = ts.adc_period_us;
		bool saved_comp_50hz = ts.comp_50hz_enabled;
		int32_t saved_time = ts.time_update;
		uint32_t saved_swin = ts.sync_window_us;
		int64_t saved_tdose = ts.target_dose;
		bool saved_tdose_en = ts.target_dose_en;
		bool saved_arr_en = ts.arr_en;

		uint32_t saved_mains_per = ts.mains_period_us;

		memset(&ts, 0, sizeof(ts));

		ts.mode = saved_mode;
		dose_parse_data(&(ts.mode));
		ts.rst_mode = saved_rst_mode;
		ts.ch_mode = (saved_ch_mode == CH_MODE_PING_PONG) ? CH_MODE_PING_PONG : CH_MODE_SINGLE;

		ts.win_n = (saved_win_n > 0) ? saved_win_n : DEFAULT_WIN_SIZE;
		ts.adc_period_us = saved_adc_period;
		ts.comp_50hz_enabled = saved_comp_50hz;
		ts.time_update = saved_time;
		ts.sync_window_us = saved_swin;
		ts.target_dose = saved_tdose;
		ts.target_dose_en = saved_tdose_en;
		ts.arr_en = saved_arr_en;
		ts.first_entry = true;

		ts.mains_period_us =
				(saved_mains_per > 0U) ?
						saved_mains_per : MAINS_DEFAULT_PERIOD_US;

		printf("Stop test\n");
	}
}

static void print_help_and_status(void) {
	char help_buf[HELP_BUF_SIZE];
	uint8_t active_win = (ts.win_n > 0) ? ts.win_n : DEFAULT_WIN_SIZE;

	int len =
			snprintf(help_buf, sizeof(help_buf),
					"\n--- Available Commands ---\n"
							"test_m:<0|1>    - Mode: 0 = settings (periodic), 1 = sync (pulse)\n"
							"test:<1|0>      - Start (1) or Stop (0) measurement\n"
							"ch_mode:<1|2>	 - Mode: 1 = one integrator, 2 = double integrator\n"
							"rst_mode:<0|1>  - Reset: 0 = Comparator IRQ, 1 = ADC predictive\n"
							"adc_period:<us> - ADC period in us: 0 = max speed, 6..10000 = fixed PWM\n"
							"cal_50hz:<0-10> - 50Hz mains noise calibration periods (0 = disable subtraction)\n"

							"mains_per:<us>  - Noise period in us (default 20000 = 50 Hz)\n"
							"mains_freq:<Hz> - Noise frequency in Hz (20.0-200.0)\n"
							"win_n:<1-32>    - Moving average window size for ADC reset (default 8)\n"
							"ttime:<ms>      - Update interval in settings mode (default 1000 ms)\n"
							"swin:<us>       - Sync window duration in us (0 = wait falling edge)\n"
							"tdose:<val>     - Target dose cutoff in ADC counts (parrots)\n"
							"tdose_en:<1|0>  - Enable (1) or Disable (0) target dose cutoff\n"
							"arr:<1|0>       - Enable (1) or Disable (0) raw ADC array print\n"
							"cap:<pF>        - Set integrator capacitor in pF (1-100000)\n"
							"volt_comp:<V>   - Set comparator / reset threshold V (0.1-4.9)\n"
							"volt_adc:<V>    - Set ADC reference voltage V (0.1-4.9)\n"
							"max_adc:<val>   - Set max ADC value in parrots (default 65535)\n"
							"?:              - Show this help\n"
							"--- Current Settings ---\n"
							"Mode:           %s\n"
							"Channel mode:	 %s\n"
							"Reset mode:     %s\n"
							"ADC period:     %lu us%s\n"
							"50Hz filter:    %s (T=%lu us / %.2f Hz)\n"
							"Window N:       %u\n"
							"Time update:    %ld ms\n"
							"Sync window:    %lu us\n"
							"Target dose:    %lld (%s)\n"
							"Array dump:     %s\n"
							"Capacitor:      %.1f pF\n"
							"Comparator V:   %.2f V\n"
							"ADC ref V:      %.2f V\n"
							"Max ADC:        %u\n"
							"------------------------\n",
					(ts.mode == TEST_MODE_SETTINGS) ? "SETTINGS (0)" : "SYNC (1)",
					(ts.ch_mode == CH_MODE_SINGLE) ?
							"One channel (1)" : "Double channel (2)",
					(ts.rst_mode == RST_MODE_ADC_PRED) ?
							"ADC predictive (1)" : "Comparator (0)",
					ts.adc_period_us,
					(ts.adc_period_us == 0) ? " (max speed)" : "",
					ts.cal_50hz_active ?
							"CALIBRATING" :
							(ts.comp_50hz_enabled ? "ON" : "OFF"),
					ts.mains_period_us,
					US_PER_SECOND_F / (float) ts.mains_period_us,
					active_win, ts.time_update, ts.sync_window_us,
					(long long) ts.target_dose,
					ts.target_dose_en ? "ON" : "OFF", ts.arr_en ? "ON" : "OFF",
					CAPACITOR, INTEGRATOR_COMP_VOLT, INTEGRATOR_ADC_VOLT,
					MAX_ADC);

	if (len > 0) {
		print_UART(out_uart, (uint8_t*) help_buf, len);
	}
}

/* ========================================================================== */
/*                 СЛОЙ 3: ГЛАВНЫЙ ПАРСЕР ВХОДЯЩИХ КОМАНД                     */
/* ========================================================================== */

void string_parse(char *buf_str) {
	// if (ts.cal_50hz_active &&
	// 	strncmp(buf_str, "test:0", 6) != 0 &&
	// 	strncmp(buf_str, "cal_50hz:0", 10) != 0 &&
	// 	strncmp(buf_str, "?:", 2) != 0)
	// {
	// 	printf("BUSY: 50Hz calibration in progress (send test:0 or cal_50hz:0 to abort)\n");
	// 	return;
	// }

	/* 1. Режим работы и запуск/остановка */
	if (strncmp(buf_str, "test_m:", 7) == 0) {
		ts.mode = (buf_str[7] == '0') ? TEST_MODE_SETTINGS : TEST_MODE_SYNC;
		dose_parse_data(&(ts.mode));
		printf("test mode: %s\n", (ts.mode == TEST_MODE_SETTINGS) ? "settings" : "sync");
	} else if (strncmp(buf_str, "test:", 5) == 0) {
		handle_test_command(buf_str[5]);

		/* 2. Настройки отсечки и скользящего окна */
	} else if (strncmp(buf_str, "rst_mode:", 9) == 0) {
		ts.rst_mode = (buf_str[9] == '1') ? RST_MODE_ADC_PRED : RST_MODE_COMPARATOR;
		Reset_Moving_Window();
		printf("Reset mode: %s\n",
				(ts.rst_mode == RST_MODE_ADC_PRED) ? "ADC predictive (1)" : "Comparator (0)");
	} else if (strncmp(buf_str, "ch_mode:", 8) == 0) {
		ts.ch_mode = (buf_str[8] == '2') ? CH_MODE_PING_PONG : CH_MODE_SINGLE;
		Reset_Integrator();
		Reset_Moving_Window();
		printf("Channel mode: %s\n",
				(ts.ch_mode == CH_MODE_PING_PONG) ? "Dual Ping-Pong (2)" : "Single (1)");
	} else if (strncmp(buf_str, "adc_period:", 11) == 0) {
		uint32_t period = strtoul(buf_str + 11, NULL, 10);
		if (period == 0U
				|| (period >= ADC_MIN_PERIOD_US && period <= ADC_MAX_PERIOD_US)) {
			ts.adc_period_us = period;
			printf("ADC period set to: %lu us%s\n", ts.adc_period_us,
					(ts.adc_period_us == 0U) ? " (max speed)" : "");
		} else {
			printf("ERROR: adc_period must be 0 or 6..10000 us\n");
		}
	} else if (strncmp(buf_str, "cal_50hz:", 9) == 0) {
		uint32_t periods = strtoul(buf_str + 9, NULL, 10);
		if (periods == 0U) {
			Stop_50Hz_Compensation();
		} else if (periods <= MAINS_CAL_MAX_PERIODS) {
			Start_50Hz_Calibration((uint8_t) periods);
		} else {
			printf("ERROR: cal_50hz must be 0..10\n");
		}
	}  else if (strncmp(buf_str, "mains_per:", 10) == 0) {
		uint32_t per = strtoul(buf_str + 10, NULL, 10);
		if (per >= MAINS_MIN_PERIOD_US && per <= MAINS_MAX_PERIOD_US) {
			ts.mains_period_us = per;
			Stop_50Hz_Compensation(); // Сбрасываем старую таблицу, так как изменился период
			printf("Noise period set to: %lu us (%.2f Hz)\n",
					ts.mains_period_us,
					US_PER_SECOND_F / (float) ts.mains_period_us);
		} else {
			printf("ERROR: mains_per must be %u..%u us\n", MAINS_MIN_PERIOD_US,
			MAINS_MAX_PERIOD_US);
		}
	} else if (strncmp(buf_str, "mains_freq:", 11) == 0) {
		float freq = atof(buf_str + 11);
		if (freq >= 20.0f && freq <= 200.0f) {
			ts.mains_period_us = (uint32_t) lroundf(US_PER_SECOND_F / freq);
			Stop_50Hz_Compensation();
			printf("Noise freq set to: %.2f Hz (period=%lu us)\n", freq,
					ts.mains_period_us);
		} else {
			printf("ERROR: mains_freq must be 20.0..200.0 Hz\n");
		}
	} else if (strncmp(buf_str, "win_n:", 6) == 0) {
		uint8_t n = (uint8_t) strtoul(buf_str + 6, NULL, 10);
		if (n >= 1 && n <= MAX_WIN_SIZE) {
			ts.win_n = n;
			Reset_Moving_Window();
			printf("Moving window size N = %u\n", ts.win_n);
		} else {
			printf("ERROR: win_n must be 1-%d\n", MAX_WIN_SIZE);
		}

		/* 3. Временные окна, целевая доза и диагностика */
	} else if (strncmp(buf_str, "ttime:", 6) == 0) {
		ts.time_update = strtol(buf_str + 6, NULL, 10);
		printf("Time update %ld ms\n", ts.time_update);
	} else if (strncmp(buf_str, "swin:", 5) == 0) {
		ts.sync_window_us = strtoul(buf_str + 5, NULL, 10);
		printf("Sync window: %lu us\n", ts.sync_window_us);
	} else if (strncmp(buf_str, "tdose:", 6) == 0) {
		ts.target_dose = strtoll(buf_str + 6, NULL, 10);
		printf("Target dose set to: %lld\n", (long long) ts.target_dose);
	} else if (strncmp(buf_str, "tdose_en:", 9) == 0) {
		ts.target_dose_en = (buf_str[9] == '1');
		printf("Target dose cutoff: %s\n", ts.target_dose_en ? "ON" : "OFF");
	} else if (strncmp(buf_str, "arr:", 4) == 0) {
		ts.arr_en = (buf_str[4] == '1');
		printf("ADC array dump: %s\n", ts.arr_en ? "ON" : "OFF");

		/* 4. Аналоговые параметры тракта */
	} else if (strncmp(buf_str, "cap:", 4) == 0) {
		float cap_value = atof(buf_str + 4);
		if (cap_value > CAP_MIN_PF && cap_value <= CAP_MAX_PF) {
			CAPACITOR = cap_value;
			printf("Capacitor set to: %.1f pF\n", CAPACITOR);
		} else {
			printf("ERROR: capacitor must be 1-100000 pF\n");
		}
	} else if (strncmp(buf_str, "volt_comp:", 10) == 0) {
		float volt_value = atof(buf_str + 10);
		if (volt_value > VOLT_MIN_V && volt_value < VOLT_MAX_V) {
			INTEGRATOR_COMP_VOLT = volt_value;
			printf("Comparator voltage set to: %.2f V\n", INTEGRATOR_COMP_VOLT);
		} else {
			printf("ERROR: voltage must be 0.1-4.9 V\n");
		}
	}

	else if (strncmp(buf_str, "volt_adc:", 9) == 0) {
		float volt_value = atof(buf_str + 9);
		if (volt_value > 0.0f && volt_value < 5.0f) {
			INTEGRATOR_ADC_VOLT = volt_value;
			printf("ADC ref voltage set to: %.2f V\n", INTEGRATOR_ADC_VOLT);
		} else {
			printf("ERROR: voltage must be 0.1-4.9 V\n");
		}
	} else if (strncmp(buf_str, "max_adc:", 8) == 0) {
		MAX_ADC = (uint16_t) strtol(buf_str + 8, NULL, 10);
		printf("MAX_ADC %u\n", MAX_ADC);

		/* 5. Ручное управление ключами и триггерами */
	} else if (strncmp(buf_str, "np:", 3) == 0) {
		if (buf_str[3] == '1') {
			HAL_GPIO_WritePin(nPR_GPIO_Port, nPR_Pin, RESET);
			HAL_GPIO_WritePin(nCLR_GPIO_Port, nCLR_Pin, SET);
			HAL_GPIO_WritePin(nPR_GPIO_Port, nPR_Pin, SET);
			printf("np ON\n");
		} else {
			HAL_GPIO_WritePin(nPR_GPIO_Port, nPR_Pin, RESET);
			printf("np OFF\n");
		}
	} else if (strncmp(buf_str, "nc:", 3) == 0) {
		if (buf_str[3] == '1') {
			HAL_GPIO_WritePin(nCLR_GPIO_Port, nCLR_Pin, RESET);
			HAL_GPIO_WritePin(nPR_GPIO_Port, nPR_Pin, SET);
			HAL_GPIO_WritePin(nCLR_GPIO_Port, nCLR_Pin, SET);
			printf("nclr ON\n");
		} else {
			HAL_GPIO_WritePin(nCLR_GPIO_Port, nCLR_Pin, RESET);
			printf("nclr OFF\n");
		}
	} else if (strncmp(buf_str, "r:", 2) == 0) {
		HAL_GPIO_WritePin(nPR_GPIO_Port, nPR_Pin, RESET);
		HAL_GPIO_WritePin(nCLR_GPIO_Port, nCLR_Pin, RESET);
		HAL_GPIO_WritePin(nPR_GPIO_Port, nPR_Pin, SET);
		HAL_GPIO_WritePin(nCLR_GPIO_Port, nCLR_Pin, SET);
		printf("RESET\n");
	} else if (strncmp(buf_str, "c:", 2) == 0) {
		if (buf_str[2] == '1') {
			HAL_GPIO_WritePin(MCU1_S2_GPIO_Port, MCU1_S2_Pin, RESET);
			printf("S1 closed (0)\n");
		} else {
			HAL_GPIO_WritePin(MCU1_S2_GPIO_Port, MCU1_S2_Pin, SET);
			printf("S1 open (1)\n");
		}
		/* 6. Справка */
	} else if (strncmp(buf_str, "?:", 2) == 0) {
		print_help_and_status();
	} else {
		printf("[ECHO] %s", buf_str);
	}
}
