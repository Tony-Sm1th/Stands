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

float CAPACITOR = 100.0f;
float INTEGRATOR_ADC_VOLT = 4.5f;
float INTEGRATOR_COMP_VOLT = 3.5f;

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
		if ((HAL_GetTick() - timeout) > 50) {
			HAL_UART_AbortTransmit(p_uart);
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
		MAX_ADC = 65535;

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

		if (ts.mode == 0) {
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
		uint8_t saved_mode = ts.mode;
		uint8_t saved_ch_mode = ts.ch_mode;
		uint8_t saved_rst_mode = ts.rst_mode;
		uint8_t saved_win_n = ts.win_n;
		int32_t saved_time = ts.time_update;
		uint32_t saved_swin = ts.sync_window_us;
		int64_t saved_tdose = ts.target_dose;
		bool saved_tdose_en = ts.target_dose_en;
		bool saved_arr_en = ts.arr_en;

		uint32_t saved_adc_period = ts.adc_period;
		uint8_t saved_cal_50hz_periods = ts.cal_50hz_periods;
		bool saved_noise_sub_en = ts.noise_sub_en;
		uint16_t saved_noise_len = ts.noise_len;
		uint16_t saved_noise_ids = ts.noise_idx;

		memset(&ts, 0, sizeof(ts));

		ts.mode = saved_mode;

		ts.rst_mode = saved_rst_mode;
		ts.ch_mode = (saved_ch_mode == 2) ? 2 : 1;
		ts.win_n = (saved_win_n > 0) ? saved_win_n : 8;
		ts.time_update = saved_time;
		ts.sync_window_us = saved_swin;
		ts.target_dose = saved_tdose;
		ts.target_dose_en = saved_tdose_en;
		ts.arr_en = saved_arr_en;
		ts.first_entry = true;

		ts.adc_period = saved_adc_period;
		ts.cal_50hz_periods = saved_cal_50hz_periods;
		ts.noise_sub_en = saved_noise_sub_en;
		ts.noise_len = saved_noise_len;
		ts.noise_idx = saved_noise_ids;

		printf("Stop test\n");
	}
}

static void print_help_and_status(void) {
	char help_buf[2048];
	uint8_t active_win = (ts.win_n > 0) ? ts.win_n : 8;

	char per_str[32];
	if (ts.adc_period == 0) {
		snprintf(per_str, sizeof(per_str), "0 (Fast One-Pulse)");
	} else {
		snprintf(per_str, sizeof(per_str), "%lu us", ts.adc_period);
	}

	char noise_str[48];
	if (ts.noise_sub_en) {
		snprintf(noise_str, sizeof(noise_str), "ACTIVE (%u periods, %u pts)",
				ts.cal_50hz_periods, ts.noise_len);
	} else {
		snprintf(noise_str, sizeof(noise_str), "OFF");
	}

	int len = snprintf(help_buf, sizeof(help_buf),
			"\n--- Available Commands ---\n"
			"test_m:<0|1>    - Mode: 0 = settings (periodic), 1 = sync (pulse)\n"
			"test:<1|0>      - Start (1) or Stop (0) measurement\n"
			"ch_mode:<1|2>   - Channels: 1 = single integrator, 2 = dual ping-pong\n"
			"rst_mode:<0|1>  - Reset: 0 = Comparator IRQ, 1 = ADC predictive\n"
			"win_n:<1-32>    - Moving average window size for ADC reset (default 8)\n"
			"adc_period:<us> - ADC period: 0 = max fast, 5-10000 = fixed PWM period us\n"
			"cal_50hz:<0-10> - 50Hz noise subtraction (SYNC only): 0=OFF, 1-10=cal periods\n"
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
			"Channel mode:   %s\n"
			"Reset mode:     %s\n"
			"Window N:       %u\n"
			"ADC period:     %s\n"
			"50Hz filter:    %s\n"
			"Time update:    %ld ms\n"
			"Sync window:    %lu us\n"
			"Target dose:    %lld (%s)\n"
			"Array dump:     %s\n"
			"Capacitor:      %.1f pF\n"
			"Comparator V:   %.2f V\n"
			"ADC ref V:      %.2f V\n"
			"Max ADC:        %u\n"
			"------------------------\n",
			(ts.mode == 0) ? "SETTINGS (0)" : "SYNC (1)",
			(ts.ch_mode == 2) ? "Double channel (2)" : "One channel (1)",
			(ts.rst_mode == 1) ? "ADC predictive (1)" : "Comparator (0)",
			active_win,
			per_str,
			noise_str,
			ts.time_update,
			ts.sync_window_us,
			(long long) ts.target_dose,
			ts.target_dose_en ? "ON" : "OFF",
			ts.arr_en ? "ON" : "OFF",
			CAPACITOR,
			INTEGRATOR_COMP_VOLT,
			INTEGRATOR_ADC_VOLT,
			MAX_ADC);

	if (len > 0) {
		print_UART(out_uart, (uint8_t*) help_buf, len);
	}
}


/* ========================================================================== */
/*                 СЛОЙ 3: ГЛАВНЫЙ ПАРСЕР ВХОДЯЩИХ КОМАНД                     */
/* ========================================================================== */

void string_parse(char *buf_str) {
	/* 1. Режим работы и запуск/остановка */
	if (strncmp(buf_str, "test_m:", 7) == 0) {
		ts.mode = (buf_str[7] == '0') ? 0 : 1;
		dose_parse_data(&(ts.mode));
		printf("test mode: %s\n", (ts.mode == 0) ? "settings" : "sync");

	} else if (strncmp(buf_str, "test:", 5) == 0) {
		handle_test_command(buf_str[5]);

		/* 2. Настройки отсечки и скользящего окна */
	} else if (strncmp(buf_str, "rst_mode:", 9) == 0) {
		ts.rst_mode = (buf_str[9] == '1') ? 1 : 0;
		Reset_Moving_Window();
		printf("Reset mode: %s\n",
				(ts.rst_mode == 1) ? "ADC predictive (1)" : "Comparator (0)");

	} else if (strncmp(buf_str, "ch_mode:", 8) == 0) {
		ts.ch_mode = (buf_str[8] == '2') ? 2 : 1;
		Reset_Integrator();
		Reset_Moving_Window();
		printf("Channel mode: %s\n",
				(ts.ch_mode == 2) ? "Dual Ping-Pong (2)" : "Single (1)");
	} else if (strncmp(buf_str, "win_n:", 6) == 0) {
		uint8_t n = (uint8_t) strtoul(buf_str + 6, NULL, 10);
		if (n >= 1 && n <= MAX_WIN_SIZE) {
			ts.win_n = n;
			Reset_Moving_Window();
			printf("Moving window size N = %u\n", ts.win_n);
		} else {
			printf("ERROR: win_n must be 1-%d\n", MAX_WIN_SIZE);
		}
	} else if (strncmp(buf_str, "adc_period:", 11) == 0) {
		uint32_t per = strtoul(buf_str + 11, NULL, 10);
		if (per == 0 || (per >= 6 && per <= 10000)) {
			ts.adc_period = per;
			if (per == 0 && ts.noise_sub_en) {
				Stop_50Hz_Calibration();
				printf(
						"ADC period: 0 (Fast One-Pulse). 50Hz subtraction disabled.\n");
			} else {
				printf("ADC period: %lu us\n", ts.adc_period);
			}
		} else {
			printf("ERROR: adc_period must be 0 or 5-10000 us\n");
		}

	} else if (strncmp(buf_str, "cal_50hz:", 9) == 0) {
		uint8_t p = (uint8_t) strtoul(buf_str + 9, NULL, 10);
		if (p <= 10) {
			ts.cal_50hz_periods = p;
			Start_50Hz_Calibration(p);
		} else {
			printf("ERROR: cal_50hz periods must be 0-10\n");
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
		if (cap_value > 0.0f && cap_value <= 100000.0f) {
			CAPACITOR = cap_value;
			printf("Capacitor set to: %.1f pF\n", CAPACITOR);
		} else {
			printf("ERROR: capacitor must be 1-100000 pF\n");
		}

	} else if (strncmp(buf_str, "volt_comp:", 10) == 0) {
		float volt_value = atof(buf_str + 10);
		if (volt_value > 0.0f && volt_value < 5.0f) {
			INTEGRATOR_COMP_VOLT = volt_value;
			printf("Comparator voltage set to: %.2f V\n", INTEGRATOR_COMP_VOLT);
		} else {
			printf("ERROR: voltage must be 0.1-4.9 V\n");
		}

	} else if (strncmp(buf_str, "volt_adc:", 9) == 0) {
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
