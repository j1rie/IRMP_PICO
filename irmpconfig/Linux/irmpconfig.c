/**********************************************************************************************************
	irmpconfig: configure and monitor IRMP Pico

	Copyright (C) 2014-2026 Joerg Riechardt

	This program is free software; you can redistribute it and/or modify
	it under the terms of the GNU General Public License as published by
	the Free Software Foundation; either version 2 of the License, or
	(at your option) any later version.

***********************************************************************************************************/

#include <stdio.h>
#include <unistd.h>
#include <stdlib.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <sysexits.h>
#include <sys/stat.h>
#include <errno.h>
#include <inttypes.h>
#include <termios.h>
#include <fcntl.h>
#include "usb_hid_keys.h"
#include <sys/ioctl.h>
#include <linux/hidraw.h>
#include <time.h>

enum access {
	ACC_GET,
	ACC_SET,
	ACC_RESET
};

enum command {
	CMD_CAPS,
	CMD_ALARM,
	CMD_IRDATA,
	CMD_KEY,
	CMD_WAKE,
	CMD_REBOOT,
	CMD_IRDATA_REMOTE,
	CMD_WAKE_REMOTE,
	CMD_REPEAT,
	CMD_EEPROM_RESET,
	CMD_EEPROM_COMMIT,
	CMD_EEPROM_GET_RAW,
	CMD_HID_TEST,
	CMD_STATUSLED,
	CMD_EMIT,
	CMD_NEOPIXEL,
	CMD_MACRO,
	CMD_MACRO_REMOTE,
	CMD_SEND_AFTER_WAKEUP,
	CMD_EEPROM_DIRTY,
};

enum status {
	STAT_CMD,
	STAT_SUCCESS,
	STAT_FAILURE
};

enum report_id {
	REPORT_ID_IR = 1,
	REPORT_ID_CONFIG_IN = 2,
	REPORT_ID_CONFIG_OUT = 3,
	REPORT_ID_KBD = 4,
	REPORT_ID_LOGGING = 5
};

enum color {
	red,
	green,
	blue,
	yellow,
	white,
	off,
	custom,
	strong_red,
	orange,
	purple,
	strong_white
};

#define IRMP_FLAG_NEW                   0x00
#define IRMP_FLAG_REPETITION            0x01
#define IRMP_FLAG_RELEASE               0x02
#define IRMP_FLAG_FORCE_RELEASE         0x04
#define IRMP_FLAG_ANY                   0x07

#define NUM_PIXELS 64

#define DATALEN 700
#define NR 12

static int irmpfd = -1;
uint8_t inBuf[64];
uint8_t outBuf[64];
unsigned int in_size = 64, out_size = 64;
char error[6] = "error";

static inline uint32_t GetUsTicks(void)
{
#ifdef CLOCK_MONOTONIC
    struct timespec tspec;
    clock_gettime(CLOCK_MONOTONIC, &tspec);
    return (tspec.tv_sec * 1000 * 1000) + (tspec.tv_nsec / 1000);
#else
    struct timeval tval;
    if (gettimeofday(&tval, NULL) < 0) {
	return 0;
    }
    return (tval.tv_sec * 1000 * 1000) + (tval.tv_usec);
#endif
}

static bool open_irmp(const char *devicename) {
	irmpfd = open(devicename, O_RDWR );
	if (irmpfd == -1) {
		printf("error opening irmp device: %s\n", strerror(errno));
		return false;
	}
	printf("opened irmp device\n");
	return true;
}

static void read_irmp(int in_size, int show_len) {
	int retVal;
	retVal = read(irmpfd, inBuf, in_size);
	if (retVal < 0) {
		printf("read error\n");
	} else {
		printf("read %d bytes:\n\t", retVal);
		for (int i = 0; i < show_len; i++)
			printf("%02hhx ", inBuf[i]);
		puts("\n");
	}
} 

static void write_irmp(int idx) {
	int retVal;
	retVal = write(irmpfd, outBuf, idx);
	if (retVal < 0) {
		printf("write error\n");
	} else {
		printf("written %d bytes:\n\t", retVal);
		for (int i = 0; i < idx; i++)
			printf("%02hhx ", outBuf[i]);
		puts("\n");
	}
}

void write_and_check(int idx, int show_len) {
	write_irmp(idx);
	read_irmp(in_size, show_len); // blocking per default, waits until data arrive
	while (inBuf[0] == REPORT_ID_KBD || inBuf[0] == REPORT_ID_IR)
		read_irmp(in_size, show_len);
	if((inBuf[0] == REPORT_ID_CONFIG_IN) && (inBuf[1] == STAT_SUCCESS) && (inBuf[2] == outBuf[2]) && (inBuf[3] == outBuf[3])) {
		puts("*****************************OK********************************\n");
	} else {
		puts("***************************ERROR*******************************\n");
	}
}

char* get_key_from_hex(uint8_t hex) {
  for(int i = 0; i < lines; i++) {
    if (hex == mapusb[i].usb_hid_key)
      return mapusb[i].key;
  }
  return error;
}

char* get_modifier_from_hex(uint8_t hex) {
  for(int i = 0; i < 10; i++) {
    if (hex == modifier[i].usb_hid_key)
      return modifier[i].key;
  }
  return error;
}

int main(int argc, const char **argv) {

	uint64_t i;
	uint16_t kk = 0x0000;
	char c, d, e;
	uint8_t s, m, l, idx = 3, eeprom_lines;
	int8_t k;
	int retValm, jump_to_firmware;
	unsigned int n;
	FILE *fp;
	char testfilename[10];
	uint16_t j = 0;
	uint16_t pc_rate[256] = {0};
	uint16_t uc_rate[256] = {0};
	uint32_t now_us;
	uint32_t last_us = 0;
	uint32_t diff_us = 0;
	uint8_t rrBuf[12];
	uint8_t first_time = 1;
	int count = 0;
	int INV_F_INT_US = 0;
	uint16_t f, g;
	int F_INTERRUPTS = 0;
	uint8_t failed = 0;
	uint8_t last_ir_was_rc6a = 1;
	uint8_t got_release = 0;
	uint8_t got_force = 0;
	time_t now;
	uint8_t log_buf[NR][ DATALEN] = {0};
	uint8_t print_next_log = 0;
	uint8_t nr;
	uint8_t got_log = 0;
	uint8_t last_protocol = 0;
	uint32_t log_now_us, log_diff_us, log_last_us = 0;
	uint8_t log_count = 0;


	open_irmp(argc>1 ? argv[1] : "/dev/irmp_pico");

	outBuf[0] = REPORT_ID_CONFIG_OUT;
	outBuf[1] = STAT_CMD;
	outBuf[2] = ACC_GET;
	goto caps;

cont:	printf("set: wakeups, macros, IR-data, keys, repeat, send_after_wakeup, alarm, commit, statusled and neopixel(s)\nset by remote: wakeups, macros and IR-data (q)\nget: wakeups, macros, IR-data, keys, repeat, send_after_wakeup, alarm, capabilities, eeprom, raw eeprom and dirty eeprom from RP2xxx (g)\nreset: wakeups, macros, IR-data, keys, repeat, send_after_wakeup, alarm and eeprom (r)\nsend IR (i)\nreboot (b)\nmonitor until ^C (m)\nrepeat rate statistics until ^C (y)\nrun test (t)\nhid test (h)\nneopixel test (n)\nrun test2 (u)\nrun test_rc6a (6)\nrun test3(z)\nexit (x)\n");
	scanf("%s", &c);

	switch (c) {

	case 's':
set:		printf("set wakeup(w)\nset macro(m)\nset IR-data(i)\nset key(k)\nset repeat(r)\nset send_after_wakeup(x)\nset alarm(a)\ncommit on RP2xxx(c)\nstatusled(s)\nneopixel(n)\n");
		scanf("%s", &d);
		memset(&outBuf[2], 0, sizeof(outBuf) - 2);
		idx = 2;
		outBuf[idx++] = ACC_SET;
		switch (d) {
		case 'w':
			printf("enter wakeup number (starting with 0)\n");
			scanf("%" SCNx8 "", &m);
			outBuf[idx++] = CMD_WAKE;
			outBuf[idx++] = m;
			printf("enter IRData (protocoladdresscommandflag)\n");
			scanf("%" SCNx64 "", &i);
			outBuf[idx++] = (i>>40) & 0xFF;
			outBuf[idx++] = (i>>24) & 0xFF;
			outBuf[idx++] = (i>>32) & 0xFF;
			outBuf[idx++] = (i>>8) & 0xFF;
			outBuf[idx++] = (i>>16) & 0xFF;
			outBuf[idx++] = i & 0xFF;
			write_and_check(idx, 4);
			break;
		case 'm':
			printf("enter macro number (starting with 0)\n");
			scanf("%" SCNx8 "", &m);
			outBuf[idx++] = CMD_MACRO;
			outBuf[idx++] = m;    // (m+1)-th macro
			printf("enter slot number, 0 for trigger\n");
			scanf("%" SCNx8 "", &s);
			outBuf[idx++] = s;    // (s+1)-th slot
			printf("enter IRData (protocoladdresscommandflag)\n");
			scanf("%" SCNx64 "", &i);
			outBuf[idx++] = (i>>40) & 0xFF;
			outBuf[idx++] = (i>>24) & 0xFF;
			outBuf[idx++] = (i>>32) & 0xFF;
			outBuf[idx++] = (i>>8) & 0xFF;
			outBuf[idx++] = (i>>16) & 0xFF;
			outBuf[idx++] = i & 0xFF;
			write_and_check(idx, 4);
			break;
		case 'i':
			printf("enter IR-data number (starting with 0)\n");
			scanf("%" SCNu8 "", &m);
			outBuf[idx++] = CMD_IRDATA;
			outBuf[idx++] = m;
			printf("enter IRData (protocoladdresscommandflag)\n");
			scanf("%" SCNx64 "", &i);
			outBuf[idx++] = (i>>40) & 0xFF;
			outBuf[idx++] = (i>>24) & 0xFF;
			outBuf[idx++] = (i>>32) & 0xFF;
			outBuf[idx++] = (i>>8) & 0xFF;
			outBuf[idx++] = (i>>16) & 0xFF;
			outBuf[idx++] = i & 0xFF;
			write_and_check(idx, 4);
			break;
		case 'k':
			printf("enter key number (starting with 0)\n");
			scanf("%" SCNu8 "", &m);
			outBuf[idx++] = CMD_KEY;
			outBuf[idx++] = m;
			printf("enter key (KEY_xxx)\n");
			scanf("%s", &c);
			for(l=0; l < lines; l++) {
			    if(!strcmp(mapusb[l].key, &c)) {
				kk = mapusb[l].usb_hid_key;
				break;
			    }
			}
			outBuf[idx++] = kk;
			printf("enter modifier (KEY_xxx or ff for none)\n");
			scanf("%s", &c);
			for(l=0; l < lines; l++) {
			    if(!strcmp(mapusb[l].key, &c)) {
				kk = mapusb[l].usb_hid_key;
				break;
			    }
			}
			outBuf[idx++] = kk;
			write_and_check(idx, 4);
			break;
		case 'r':
			printf("set repeat delay(0)\nset repeat period(1)\nset repeat timeout(2)\n");
			scanf("%" SCNu8 "", &m);
			outBuf[idx++] = CMD_REPEAT;
			outBuf[idx++] = m;
			printf("enter value (dec)\n");
			scanf("%" SCNu16 "", &kk);
			outBuf[idx++] = kk & 0xFF;
			outBuf[idx++] = (kk>>8) & 0xFF;
			write_and_check(idx, 4);
			break;
		case 'x':
			outBuf[idx++] = CMD_SEND_AFTER_WAKEUP;
			printf("enter send_after_delay (dec)\n");
			scanf("%" SCNu8 "", &s);
			outBuf[idx++] = s;
			write_and_check(idx, 4);
			break;
		case 'a':
			outBuf[idx++] = CMD_ALARM;
			printf("enter alarm\n");
			scanf("%" SCNx64 "", &i);
			memcpy(&outBuf[idx], &i, 4);
			write_and_check(idx + 4, 4);
			break;
		case 'c':
			outBuf[idx++] = CMD_EEPROM_COMMIT;
			write_and_check(idx, 4);
			break;
		case 's':
			outBuf[idx++] = CMD_STATUSLED;
			printf("enter 1 for on, 0 for off\n");
			scanf("%" SCNx8 "", &s);
			outBuf[idx++] = s;
			write_and_check(idx, 4);
			break;
		case 'n':
			outBuf[idx++] = CMD_NEOPIXEL;
			printf("enter led number (starting with 1)\n");
			scanf("%" SCNu8 "", &s);
			outBuf[idx++] = 3 * s;
			outBuf[idx++] = (s - 1) / 19;
			outBuf[idx++] = 3 * ((s - 1) % 19) + 1;
			idx += 3 * ((s - 1) % 19);
color: printf("red(r)\ngreen(g)\nblue(b)\nyellow(y)\nwhite(w)\noff(o)\ncustom(c)\nstrong_red(s)\norange(a)\npurple(p)\nstrong_white(x)\n");
			scanf("%s", &e);
			switch (e) {
			case 'r':
				outBuf[idx++] = 3;
				outBuf[idx++] = 0;
				outBuf[idx++] = 0;
				write_and_check(idx, 4);
				break;
			case 'g':
				outBuf[idx++] = 0;
				outBuf[idx++] = 4;
				outBuf[idx++] = 0;
				write_and_check(idx, 4);
				break;
			case 'b':
				outBuf[idx++] = 0;
				outBuf[idx++] = 0;
				outBuf[idx++] = 12;
				write_and_check(idx, 4);
				break;
			case 'y':
				outBuf[idx++] = 4;
				outBuf[idx++] = 2;
				outBuf[idx++] = 0;
				write_and_check(idx, 4);
				break;
			case 'w':
				outBuf[idx++] = 3;
				outBuf[idx++] = 3;
				outBuf[idx++] = 2;
				write_and_check(idx, 4);
				break;
			case 'o':
				outBuf[idx++] = 0;
				outBuf[idx++] = 0;
				outBuf[idx++] = 0;
				write_and_check(idx, 4);
				break;
			case 'c':
				printf("enter red in dec\n");
				scanf("%" SCNu8 "", &s);
				outBuf[idx++] = s;
				printf("enter green in dec\n");
				scanf("%" SCNu8 "", &s);
				outBuf[idx++] = s;
				printf("enter blue in dec\n");
				scanf("%" SCNu8 "", &s);
				outBuf[idx++] = s;
				write_and_check(idx, 4);
				break;
			case 's':
				outBuf[idx++] = 255;
				outBuf[idx++] = 0;
				outBuf[idx++] = 0;
				write_and_check(idx, 4);
				break;
			case 'a':
				outBuf[idx++] = 8;
				outBuf[idx++] = 2;
				outBuf[idx++] = 0;
				write_and_check(idx, 4);
				break;
			case 'p':
				outBuf[idx++] = 8;
				outBuf[idx++] = 0;
				outBuf[idx++] = 8;
				write_and_check(idx, 4);
				break;
			case 'x':
				outBuf[idx++] = 255;
				outBuf[idx++] = 255;
				outBuf[idx++] = 255;
				write_and_check(idx, 4);
				break;
			default:
				goto color;
			}
			break;
		default:
			goto set;
		}
		break;

	case 'q':
Set:		printf("set wakeup with remote control(w)\nset macro with remote control(m)\nset IR-data with remote control(i)\n");
		scanf("%s", &d);
		memset(&outBuf[2], 0, sizeof(outBuf) - 2);
		idx = 2;
		outBuf[idx++] = ACC_SET;
		switch (d) {
		case 'w':
			printf("enter wakeup number (starting with 0)\n");
			scanf("%" SCNx8 "", &m);
			outBuf[idx++] = CMD_WAKE_REMOTE;
			outBuf[idx++] = m;
			break;
		case 'm':
			printf("enter macro number (starting with 0)\n");
			scanf("%" SCNx8 "", &m);
			outBuf[idx++] = CMD_MACRO_REMOTE;
			outBuf[idx++] = m;    // (m+1)-th macro
			printf("enter slot number, 0 for trigger\n");
			scanf("%" SCNx8 "", &s);
			outBuf[idx++] = s;    // (s+1)-th slot
			break;
		case 'i':
			printf("enter IR-data number (starting with 0)\n");
			scanf("%" SCNu8 "", &m);
			outBuf[idx++] = CMD_IRDATA_REMOTE;
			outBuf[idx++] = m;
			break;
		default:
			goto Set;
		}
		write_and_check(idx, 4);
		break;

	case 'g':
get:		printf("get wakeup(w)\nget macro(m)\nget IR-data (i)\nget key(k)\nget repeat(r)\nget send_after_weakeup(x)\nget caps(c)\nget alarm(a)\nget eeprom(e)\nget raw eeprom from RP2xxx(p)\nget dirty eeprom from RP2xxx(d)\n");
		scanf("%s", &d);
		memset(&outBuf[2], 0, sizeof(outBuf) - 2);
		idx = 2;
		outBuf[idx++] = ACC_GET;
		switch (d) {
		case 'w':
			printf("enter wakeup number (starting with 0)\n");
			scanf("%" SCNx8 "", &m);
			outBuf[idx++] = CMD_WAKE;
			outBuf[idx++] = m;
			write_and_check(idx, 10);
			break;
		case 'm':
			printf("enter macro number (starting with 0)\n");
			scanf("%" SCNx8 "", &m);
			outBuf[idx++] = CMD_MACRO;
			outBuf[idx++] = m;    // (m+1)-th macro
			printf("enter slot number, 0 for trigger\n");
			scanf("%" SCNx8 "", &s);
			outBuf[idx++] = s;    // (s+1)-th slot
			write_and_check(idx, 10);
			break;
		case 'i':
			printf("enter IR-data number (starting with 0)\n");
			scanf("%" SCNu8 "", &m);
			outBuf[idx++] = CMD_IRDATA;
			outBuf[idx++] = m;
			write_and_check(idx, 10);
			break;
		case 'k':
			printf("enter key number (starting with 0)\n");
			scanf("%" SCNu8 "", &m);
			outBuf[idx++] = CMD_KEY;
			outBuf[idx++] = m;
			write_and_check(idx, 6);
			break;
		case 'r':
			printf("get repeat delay(0)\nget repeat period(1)\nget repeat timeout(2)\n");
			scanf("%" SCNu8 "", &m);
			outBuf[idx++] = CMD_REPEAT;
			outBuf[idx++] = m;
			write_and_check(idx, 6);
			break;
		case 'x':
			outBuf[idx++] = CMD_SEND_AFTER_WAKEUP;
			write_and_check(idx, 5);
			break;
		case 'a':
			outBuf[idx++] = CMD_ALARM;
			write_and_check(idx, 8);
			break;
		case 'c':
caps:			jump_to_firmware = 0;
			outBuf[idx++] = CMD_CAPS;
			for (l = 0; l < 20; l++) { // for safety stop after 20 loops
				outBuf[idx] = l;
				write_irmp(idx+1);
				read_irmp(in_size, l == 0 ? 9 : in_size); // TODO does this still hang every other time on my Asus P8H67-M Evo USB 3.0 port?
				while (inBuf[0] == REPORT_ID_KBD || inBuf[0] == REPORT_ID_IR)
					read_irmp(in_size, l == 0 ? 9 : in_size);
				if (!l) { // first query for slots and depth
					printf("number of keys: %u\n", inBuf[4]);
					printf("number of wakeups (including reboot): %u\n", inBuf[6]);
					printf("hid in report count: %u\n", inBuf[7]);
					printf("hid out report count: %u\n", inBuf[8]);
					printf("number of macros: %u\n", inBuf[9]);
					printf("macro depth: %u\n", inBuf[10]);
					eeprom_lines = inBuf[4];
				} else {
					if(!jump_to_firmware) { // queries for supported_protocols
						printf("protocols: ");
						for (s = 4; s < in_size; s++) {
							if (!inBuf[s]) { // NULL termination
								printf("\n\n");
								jump_to_firmware = 1;
								goto again;
							}
							printf("%u ", inBuf[s]);
						}
					} else { // queries for firmware
						printf("firmware: ");
						for (s = 4; s < in_size; s++) {
							if (!inBuf[s]) { // NULL termination
								printf("\n\n");
								goto out;
							}
							printf("%c", inBuf[s]);
						}
					}
				}
				printf("\n\n");
again:			;
			}
			break;
		case 'e':
			for (l = 0; l < eeprom_lines; l++) {
				outBuf[idx++] = CMD_IRDATA;
				outBuf[idx++] = l;
				write(irmpfd, outBuf, idx);
				read(irmpfd, inBuf, 10);
				printf("%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx", inBuf[4],inBuf[6],inBuf[5],inBuf[8],inBuf[7],inBuf[9]);
				printf(" ");
				idx = 3;
				outBuf[idx++] = CMD_KEY;
				outBuf[idx++] = l;
				write(irmpfd, outBuf, idx);
				read(irmpfd, inBuf, 6);
				for(n=0; n < lines-1; n++) {
					if(mapusb[n].usb_hid_key == inBuf[5]) {
						printf("%s|", mapusb[n].key);
					}
				}
				for(int n=0; n < lines-1; n++) {
					if(mapusb[n].usb_hid_key == inBuf[4]) {
						printf("%s", mapusb[n].key);
					}
				}
				printf("\n");
				idx = 3;
			}
			goto out;
			break;
		case 'p':
			outBuf[idx++] = CMD_EEPROM_GET_RAW;
			for(k = 31; k >= 0; k--) { // FLASH_SECTOR_SIZE * nr_sectors / size
				outBuf[idx] = k;
				for(l = 0; l < 32; l++) { // size / 32
					outBuf[idx+1] = l;
					write(irmpfd, outBuf, idx+2);
					retValm = read(irmpfd, inBuf, in_size);
					if (retValm < 0) {
						printf("read error\n");
					} else {
						for (int i = 4; i < 36; i++) // 32
							printf("%02hhx ", inBuf[i]);
					}
				}
				printf("\n");
			}
			break;
		case 'd':
			outBuf[idx++] = CMD_EEPROM_DIRTY;
			write_and_check(idx, 5);
			break;
		default:
			goto get;
		}
out:
		break;

	case 'r':
reset:		printf("reset wakeup(w)\nreset macro slot(m)\nreset IR-data(i)\nreset key(k)\nreset repeat(r)\nreset send_after_wakeup(x)\nreset alarm(a)\nreset eeprom(e)\n");
		scanf("%s", &d);
		memset(&outBuf[2], 0, sizeof(outBuf) - 2);
		idx = 2;
		outBuf[idx++] = ACC_RESET;
		switch (d) {
		case 'w':
			printf("enter slot number (starting with 0)\n");
			scanf("%" SCNx8 "", &m);
			outBuf[idx++] = CMD_WAKE;
			outBuf[idx++] = m;
			break;
		case 'm':
			printf("enter macro number (starting with 0)\n");
			scanf("%" SCNx8 "", &m);
			outBuf[idx++] = CMD_MACRO;
			outBuf[idx++] = m;    // (m+1)-th macro
			printf("enter slot number, 0 for trigger\n");
			scanf("%" SCNx8 "", &s);
			outBuf[idx++] = s;    // (s+1)-th slot
			break;
		case 'i':
			printf("enter IR-data number (starting with 0)\n");
			scanf("%" SCNu8 "", &m);
			outBuf[idx++] = CMD_IRDATA;
			outBuf[idx++] = m;
			break;
		case 'k':
			printf("enter key number (starting with 0)\n");
			scanf("%" SCNu8 "", &m);
			outBuf[idx++] = CMD_KEY;
			outBuf[idx++] = m;
			break;
		case 'r':
			printf("reset repeat delay(0)\nreset repeat period(1)\nreset repeat timeout(2)\n");
			scanf("%" SCNu8 "", &m);
			outBuf[idx++] = CMD_REPEAT;
			outBuf[idx++] = m;
			break;
		case 'x':
			outBuf[idx++] = CMD_SEND_AFTER_WAKEUP;
			break;
		case 'e':
			outBuf[idx++] = CMD_EEPROM_RESET;
			break;
		case 'a':
			outBuf[idx++] = CMD_ALARM;
			break;
		default:
			goto reset;
		}
		write_and_check(idx, 4);
		break;

	case 'i':
		printf("enter IRData (protocoladdresscommandflag)\n");
		scanf("%" SCNx64 "", &i);
		memset(&outBuf[2], 0, sizeof(outBuf) - 2);
		idx = 2;
		outBuf[idx++] = ACC_SET;
		outBuf[idx++] = CMD_EMIT;
		outBuf[idx++] = (i>>40) & 0xFF;
		outBuf[idx++] = (i>>24) & 0xFF;
		outBuf[idx++] = (i>>32) & 0xFF;
		outBuf[idx++] = (i>>8) & 0xFF;
		outBuf[idx++] = (i>>16) & 0xFF;
		outBuf[idx++] = i & 0xFF;
		write_and_check(idx, 4);
		break;

	case 'b':
		memset(&outBuf[2], 0, sizeof(outBuf) - 2);
		idx = 2;
		outBuf[idx++] = ACC_SET;
		outBuf[idx++] = CMD_REBOOT;
		write_and_check(idx, 4);
		close(irmpfd);
		break;

	case 'm':
		goto monit;
		break;

	case 'y':
		goto rate;
		break;

	case 'n':
		memset(&outBuf[2], 0, sizeof(outBuf) - 2);
		idx = 2;
		outBuf[idx++] = ACC_SET;
		outBuf[idx++] = CMD_NEOPIXEL;
		outBuf[idx++] = NUM_PIXELS * 3;
		for (m = 0; m < 3; m++) {
			for (s = 0; s < (NUM_PIXELS + 18) / 19; s++) {
				idx = 5;
				outBuf[idx++] = s; // chunk s
				outBuf[idx++] = 0;
				for (i = 0; i < 19; i++) {
					if (s * 19 + i < NUM_PIXELS) {
						outBuf[idx++] = s * 19 + i;
						outBuf[idx++] = 64 - s * 19 - i;
						outBuf[idx++] = 0;
					}
				}
				write_and_check(idx, 4);
			}
			usleep(1000000);
			for (s = 0; s < (NUM_PIXELS + 18) / 19; s++) {
				idx = 5;
				outBuf[idx++] = s; // chunk s
				outBuf[idx++] = 0;
				for (i = 0; i < 19; i++) {
					if (s * 19 + i < NUM_PIXELS) {
						outBuf[idx++] = 64 - s * 19 - i;
						outBuf[idx++] = s * 19 + i;
						outBuf[idx++] = 0;
					}
				}
				write_and_check(idx, 4);
			}
			usleep(1000000);
		}
		for (s = 0; s < (NUM_PIXELS + 18) / 19; s++) {
			idx = 5;
			outBuf[idx++] = s; // chunk s
			outBuf[idx++] = 0;
			for (i = 0; i < 19; i++) {
				if (s * 19 + i < NUM_PIXELS) {
					outBuf[idx++] = 0;
					outBuf[idx++] = 0;
					outBuf[idx++] = 0;
				}
			}
			write_and_check(idx, 4);
		}
		break;

	case 't':
		goto test;
		break;

	case 'u':
		goto test2;
		break;

	case '6':
		goto test_rc6a;
		break;

	case 'z':
		goto test3;
		break;


	case 'x':
		goto exit;
		break;

	case 'h':
		memset(&outBuf[2], 0, sizeof(outBuf) - 2);
		for(l = 2; l < out_size; l++){
			outBuf[l] = l - 1; // ACC_SET ...
		}
		outBuf[3] = CMD_HID_TEST;
		write_and_check(out_size, in_size);
		break;

	default:
		goto cont;
	}

	goto cont;

monit:	memset(inBuf, 0, sizeof(inBuf));
	while(true) {
		retValm = read(irmpfd, inBuf, in_size);
		if (retValm >= 0 && (inBuf[0] == REPORT_ID_KBD || inBuf[0] == REPORT_ID_IR || inBuf[0] == REPORT_ID_LOGGING)) {
			printf("read %d bytes:\n\t", retValm);
			for (l = 0; l < retValm; l++)
				printf("%02hhx ", inBuf[l]);
			printf("\n");

			if (inBuf[0] == REPORT_ID_KBD) {
				if (!inBuf[1] && !inBuf[3])
					printf("release\n");
				else
					printf("modifier|key: %s|%s\n", get_modifier_from_hex(inBuf[1]), get_key_from_hex(inBuf[3]));
			}

			if (inBuf[0] == REPORT_ID_IR) {
				INV_F_INT_US = inBuf[56];
				F_INTERRUPTS = inBuf[63] << 8 | inBuf[62];
				printf("converted to protocoladdresscommandflag:\n\t");
				printf("%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx   delta: %f min_delta: %f max_delta: %f upper_border: %f same key: %d timeout: %d repeat detected: %d release_pending: %d\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6], ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000, ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000, ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000, ((float)(inBuf[51] * 0xFF + inBuf[50]) * inBuf[56]) / 1000, inBuf[54], inBuf[61], inBuf[60], inBuf[59]);
				if (inBuf[6] & IRMP_FLAG_RELEASE)
					printf("release\n");
				if (inBuf[6] & IRMP_FLAG_FORCE_RELEASE)
					printf("force release\n");
			}

			if (inBuf[0] == REPORT_ID_LOGGING) {
				log_now_us = GetUsTicks();
				log_diff_us = log_now_us - log_last_us;
				//printf("\tlog diff: %.2f\n\n", (double)(log_diff_us) / 1000);
				log_last_us = log_now_us;
				if (((double)(log_diff_us) / 1000) < 4) {
					log_count++;
				} else {
					log_count = 0;
				}

				printf("\t");
				for (l = 1; l <= retValm; l++) {
					f = inBuf[l];
					if (f == 0xff) {
						l++;
						f = inBuf[l];
						if (l == 2) f += 2; // STARTCYCLES
						l++;
						f += inBuf[l] << 8;
					} else {
						if (l == 1 && f > 0) f += 2; // STARTCYCLES
					}
					if (f)
						printf("%d%s ", f, l%2 ? (log_count%2 ? "x1" : "x0") : (log_count%2 ? "x0" : "x1"));
					else
						break;
				}
				printf("\n\t");
				for (l = 1; l <= retValm; l++) {
					f = inBuf[l];
					if (f == 0xff) {
						l++;
						f = inBuf[l];
						if (l == 2) f += 2; // STARTCYCLES
						l++;
						f += inBuf[l] << 8;
					} else {
						if (l == 1 && f > 0) f += 2; // STARTCYCLES
					}
					if (f)
						for(g = 0; g < f; g++)
							printf("%s", l%2 ? (log_count%2 ? "1" : "0") : (log_count%2 ? "0" : "1"));
					else
						break;
				}
				printf("\n\t");
				for (l = 1; l <= retValm; l++) {
					f = inBuf[l];
					if (f == 0xff) {
						l++;
						f = inBuf[l];
						if (l == 2) f += 2; // STARTCYCLES
						l++;
						f += inBuf[l] << 8;
					} else {
						if (l == 1 && f > 0) f += 2; // STARTCYCLES
					}
					if (f)
						printf("%d%s ", f * INV_F_INT_US, l%2 ? (log_count%2 ? "ms1" : "ms0") : (log_count%2 ? "ms0" : "ms1"));
					else
					    break;
				}
				printf("\n");
				printf("INV_F_INT_US: %d F_INTERRUPTS: %d\n", INV_F_INT_US, F_INTERRUPTS);
			}

			now_us = GetUsTicks();
			diff_us = now_us - last_us;
			printf("\tdiff: %.2f\n\n", (double)(diff_us) / 1000);
			last_us = now_us;
		}
	}

rate:	count = 0;
	while(true) {
		retValm = read(irmpfd, inBuf, in_size);
		if (retValm >= 0) {
			if (inBuf[0] == REPORT_ID_IR && !(inBuf[6] & IRMP_FLAG_RELEASE)) {
				printf("%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
				now_us = GetUsTicks();
				diff_us = now_us - last_us;
				last_us = now_us;
				if (first_time) {
					for(l=0;l<5;l++) {
						rrBuf[l] = inBuf[l+1];
					first_time = 0;
					}
				} else {
					if (inBuf[1] != rrBuf[0]) {
						printf("protocol changed, stopping\n");
						goto exit;
					}
					uint8_t same_key = inBuf[2] == rrBuf[1] && inBuf[3] == rrBuf[2] && inBuf[4] == rrBuf[3] && inBuf[5] == rrBuf[4];
					if (same_key && (inBuf[6] & IRMP_FLAG_REPETITION)) {
						if ((diff_us + 500) / 1000 <= 255) {
							pc_rate[(diff_us + 500) / 1000]++;
							uc_rate[(((inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) + 500) / 1000]++;
							printf("delta: %f\n", ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000);
							printf("min_delta: %f\n", ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000);
							printf("max_delta: %f\n", ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000);
							printf("max/min: %f %%\n", (((float)(inBuf[49] * 0xFF + inBuf[48]))/((float)(inBuf[53] * 0xFF + inBuf[52])) - 1) * 100);
						}
						printf("***********************\n");
						printf("*** pc rate - count ***\n");
						for(l=0;l<255;l++) {
							if (pc_rate[l]) printf("***     %03d - %04d  ***\n", l, pc_rate[l]);
						}
						printf("***********************\n");
						printf("*** uc rate - count ***\n");
						for(l=0;l<255;l++) {
							if (uc_rate[l]) printf("***     %03d - %04d  ***\n", l, uc_rate[l]);
						}
						printf("***********************\n");
						if (got_release) printf("++++ RELEASE ++++\n");
						if (got_force) printf("++++ FORCE ++++\n");
						count++;
					}
					if (!same_key) {
						printf("key changed, diff_ms: %d, delta: %f\n\n", (diff_us + 500) / 1000, ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000);
						for(l=1;l<5;l++) {
							rrBuf[l] = inBuf[l+1];
						}
						continue;
					}
					if ((inBuf[6] & IRMP_FLAG_ANY) == IRMP_FLAG_NEW) {
						printf("new key, diff_ms: %d, delta: %f\n", (diff_us + 500) / 1000, ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000);
					}
					if (inBuf[6] & IRMP_FLAG_FORCE_RELEASE) {
						printf("force new key, diff_ms: %d, delta: %f\n", (diff_us + 500) / 1000, ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000);
						got_force = 1;
					}
				}
				printf("\n");
			}
			if (inBuf[0] == REPORT_ID_IR && (inBuf[6] & IRMP_FLAG_RELEASE)) {
				got_release = 1;
				printf("%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
			}
		}
	}

test:	sprintf(testfilename, "test%u", j); printf("write into %s\n", testfilename); // if directory, it needs to exist (or be created)!
	fp = fopen(testfilename, "w");
	while(true) {
		retValm = read(irmpfd, inBuf, in_size);
		if (retValm >= 0 && inBuf[0] == REPORT_ID_IR) {
			printf("%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
			fprintf(fp, "%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
			if (inBuf[1] == 0x3c && inBuf[3] == 0 && inBuf[2] == 0 && inBuf[5] == 0 && inBuf[4] == 0x3f && (inBuf[6] == 0x02)) { // 3c0000003f02, stopsequence TODO make configurable
				printf("received stopsequence\n");
				fclose(fp);
				j++;
				if (j >= 200) { // TODO make number of tests configurable
					printf("exit\n");
					goto exit;
				}
				goto test;
			}
		}
	}

test2:	sprintf(testfilename, "test2_%u", j); printf("write into %s\n", testfilename); // if directory, it needs to exist (or be created)!
	fp = fopen(testfilename, "w");
	while(true) {
		retValm = read(irmpfd, inBuf, in_size);
		if (retValm >= 0 && inBuf[0] == REPORT_ID_IR) {
			printf("%s%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", first_time ? "-----NEW-----\n" : "", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
			if (first_time) {
				fprintf(fp, "-----NEW-----\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
				for(l=0;l<5;l++) {
					rrBuf[l] = inBuf[l+1];
				first_time = 0;
				}
			} else {
				uint8_t same_key = inBuf[1] == rrBuf[0] && inBuf[2] == rrBuf[1] && inBuf[3] == rrBuf[2] && inBuf[4] == rrBuf[3] && inBuf[5] == rrBuf[4];
				if (same_key && (inBuf[6] & IRMP_FLAG_REPETITION)) {
					if (!count) fprintf(fp, "%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
					count++;
					uc_rate[(((inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) + 500) / 1000]++;
					}
				if (same_key && (inBuf[6] & IRMP_FLAG_RELEASE)) {
					if (!count) fprintf(fp, "%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
					//count++;
					//uc_rate[(((inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) + 500) / 1000]++;
					}
				else if ((inBuf[6] & IRMP_FLAG_ANY) == IRMP_FLAG_NEW || (inBuf[6] & IRMP_FLAG_FORCE_RELEASE)) {
					printf("*** uc rate - count ***\n");
					fprintf(fp, "*** uc rate - count ***\n");
					for(l=0;l<255;l++) {
						if (uc_rate[l]) {
							printf("***     %03d - %04d  ***\n", l, uc_rate[l]);
							fprintf(fp, "***     %03d - %04d  ***\n", l, uc_rate[l]);
						}
					}
					printf("***********************\n");
					//printf("-----new-----, count: %d %s\n", count, count == 255 || (count == 257 && (inBuf[1] == 0x02)) || (count == 0 && inBuf[1] == 0x12) || (count == 254 && inBuf[1] == 0x13) || (count == 511 && inBuf[1] == 0x2f) ? "OK" : "FAILED");
					//if (!(count == 255 || (count == 257 && inBuf[1] == 0x02) || (count == 0 && inBuf[1] == 0x12) || (count == 254 && inBuf[1] == 0x13) || (count == 511 && inBuf[1] == 0x2f))) {
					printf("-----new-----, count: %d %s\n", count, count == 255 || (count == 257 && (rrBuf[0] == 0x01)) || (count == 0 && rrBuf[0] == 0x12) || (count == 254 && rrBuf[0] == 0x12) || (count == 511 && rrBuf[0] == 0x29) ? "OK" : "FAILED");
					if (!(count == 255 || (count == 257 && rrBuf[0] == 0x01) || (count == 0 && rrBuf[0] == 0x12) || (count == 254 && rrBuf[0] == 0x12) || (count == 511 && rrBuf[0] == 0x29))) {
						failed = 1;
						printf("FAILED\n");
					}
					fprintf(fp, "-----new----- count: %d %s\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", count, (count == 255 || (count == 257 && rrBuf[0] == 0x01) || (count == 0 && rrBuf[0] == 0x12) || (count == 254 && rrBuf[0] == 0x12) || (count == 511 && rrBuf[0] == 0x29)) ? "OK" : "FAILED", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
					for(l=0;l<5;l++) {
						rrBuf[l] = inBuf[l+1];
					}
					count = 0;
					memset(uc_rate, 0, sizeof(uc_rate));
					fflush(fp);
				}
				else if (!same_key) {
					printf("-----change----- count: %d %s\n", count, count == 255 ? "OK" : "");
					fprintf(fp, "-----change----- count: %d %s\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", count, count == 255 ? "OK" : "", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
					for(l=0;l<5;l++) {
						rrBuf[l] = inBuf[l+1];
					}
					count = 0;
				}
				if (inBuf[6] & IRMP_FLAG_FORCE_RELEASE) {
					printf("IRMP_FLAG_FORCE_RELEASE\n");
					fprintf(fp, "IRMP_FLAG_FORCE_RELEASE\n");
				}
				if (inBuf[1] == 0x3c && inBuf[3] == 0 && inBuf[2] == 0 && inBuf[5] == 0 && inBuf[4] == 0x3f && (inBuf[6] == 0x02)) { // 3c0000003f02, stopsequence TODO make configurable
					printf("-----STOP----- count: %d %s\n", count, count == 255 ? "OK" : "");
					fprintf(fp, "-----STOP----- count: %d %s\n", count, count == 255 ? "OK" : "");
					printf("TEST %s\n", failed ? "FAILED" : "PASSED");
					fprintf(fp, "TEST %s\n", failed ? "FAILED" : "PASSED");
					fclose(fp);
					j++;
					if (j >= 1) { // TODO make number of tests configurable
						printf("exit\n");
						goto exit;
					}
					goto test2;
				}
			}
		}
	}

test_rc6a: memset(inBuf, 0, sizeof(inBuf));
	while(true) {
		retValm = read(irmpfd, inBuf, in_size);
		if (retValm >= 0 && (inBuf[0] == REPORT_ID_IR || inBuf[0] == REPORT_ID_LOGGING)) {
			/*printf("read %d bytes:\n\t", retValm);
			for (l = 0; l < retValm; l++)
				printf("%02hhx ", inBuf[l]);
			printf("\n");*/

			if (inBuf[0] == REPORT_ID_IR) {
				INV_F_INT_US = inBuf[56];
				F_INTERRUPTS = inBuf[63] << 8 | inBuf[62];
				if (inBuf[1] != 0x15) { // !RC6A
					printf("converted to protocoladdresscommandflag:\n\t");
					printf("%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx   delta: %f min_delta: %f max_delta: %f upper_border: %f same key: %d timeout: %d repeat detected: %d\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6], ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000, ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000, ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000, ((float)(inBuf[51] * 0xFF + inBuf[50]) * inBuf[56]) / 1000, inBuf[54], inBuf[61], inBuf[60]);
					if (inBuf[6] & IRMP_FLAG_RELEASE)
						printf("release\n");
					last_ir_was_rc6a = 0;
				} else {
					last_ir_was_rc6a =1;
				}
			}

			if (inBuf[0] == REPORT_ID_LOGGING && !last_ir_was_rc6a) {
				printf("\t");
				for (l = 1; l <= retValm; l++) {
					f = inBuf[l];
					if (f == 0xff) {
						l++;
						f = inBuf[l];
						if (l == 2) f += 2; // STARTCYCLES
						l++;
						f |= inBuf[l] << 8;
					} else {
						if (l == 1 && f > 0) f += 2; // STARTCYCLES
					}
					if (f)
						printf("%d%s ", f, l%2 ? "x0" : "x1");
					else
						break;
				}
				printf("\n\t");
				for (l = 1; l <= retValm; l++) {
					f = inBuf[l];
					if (f == 0xff) {
						l++;
						f = inBuf[l];
						l++;
						f |= inBuf[l] << 8;
					}
					if (f)
						for(g = 0; g < f; g++)
							printf("%s", l%2 ? "0" : "1");
					else
						break;
				}
				printf("\n\t");
				for (l = 1; l <= retValm; l++) {
					f = inBuf[l];
					if (f == 0xff) {
						l++;
						f = inBuf[l];
						l++;
						f |= inBuf[l] << 8;
					}
					if (f)
						printf("%d%s ", f * INV_F_INT_US, l%2 ? "ms0" : "ms1");
					else
					    break;
				}
				printf("\n");
				printf("INV_F_INT_US: %d F_INTERRUPTS: %d\n", INV_F_INT_US, F_INTERRUPTS);
			}
			now_us = GetUsTicks();
			diff_us = now_us - last_us;
			if (!last_ir_was_rc6a) printf("\tdiff: %.2f\n\n", (double)(diff_us) / 1000);
			last_us = now_us;
		}
	}

test3:	sprintf(testfilename, "test3_%u", j); printf("write into %s\n", testfilename); // if directory, it needs to exist (or be created)!
	fp = fopen(testfilename, "w");
	count = 0;
	rrBuf[0] = 0xFF;
	nr = 0;
	print_next_log = 0;
	memset(log_buf, 0, NR * DATALEN);
	(void)last_protocol;
	while(true) {
		if (print_next_log && got_log) {
			printf("\nLOG  nr: %02d\n\t", nr <= 0 ? nr + NR : nr );
			fprintf(fp, "\nLOG  nr: %02d\n\t", nr <= 0 ? nr + NR : nr );
			for (m = 0; m < NR; m++) {
				printf("%02d: ", m + 1);
				fprintf(fp, "%02d: ", m + 1);
				for (l = 0; l < 63; l++) {
					f = log_buf[m][l];
					if (f == 0xff) {
						l++;
						f = log_buf[m][l];
						if (l == 1) f += 2; // STARTCYCLES
						l++;
						f += log_buf[m][l] << 8;
					} else {
						if (l == 0 && f > 0) f += 2; // STARTCYCLES
					}
					if (f) {
						printf("%02d%s ", f, l%2 ? "x1" : "x0"); // valid only for first chunk, TODO if diff < 4 ms toggeln
						fprintf(fp, "%02d%s ", f, l%2 ? "x1" : "x0");
					}
					else
						break;
				}
				printf("\n\t");
				fprintf(fp, "\n\t");
			}
			printf("\n");
			fprintf(fp, "\n");
			fflush(fp);
			print_next_log--;
			got_log = 0;
		}
		retValm = read(irmpfd, inBuf, in_size);
		if (retValm >= 0) {
			if (inBuf[0] == REPORT_ID_IR) {
				now_us = GetUsTicks();
				diff_us = now_us - last_us;
				last_us = now_us;
				if (inBuf[1] != rrBuf[0]) {
					time(&now);
					printf("\n\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
					printf("protocol changed, diff_ms: %d time: %s\n", (diff_us + 500) / 1000, ctime(&now));
					fprintf(fp, "\n\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6]);
					fprintf(fp, "protocol changed, diff_ms: %d time: %s\n", (diff_us + 500) / 1000, ctime(&now));
					//if (last_protocol != inBuf[1])
						//last_protocol = rrBuf[0];
					for(l=0;l<5;l++) {
						rrBuf[l] = inBuf[l+1];
					}
					count = 0;
					fflush(fp);
					//if (last_protocol != inBuf[1])
						print_next_log = 2;
					continue;
				}
				uint8_t same_key = inBuf[2] == rrBuf[1] && inBuf[3] == rrBuf[2] && inBuf[4] == rrBuf[3] && inBuf[5] == rrBuf[4];
				if (!same_key) {
					time(&now);
					printf("\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx   delta: %f min_delta: %f max_delta: %f upper_border: %f same key: %d timeout: %d repeat detected: %d\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6], ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000, ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000, ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000, ((float)(inBuf[51] * 0xFF + inBuf[50]) * inBuf[56]) / 1000, inBuf[54], inBuf[61], inBuf[60]);
					printf("key changed, diff_ms: %d, count: %d\n", (diff_us + 500) / 1000, count);
					fprintf(fp, "\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx   delta: %f min_delta: %f max_delta: %f upper_border: %f same key: %d timeout: %d repeat detected: %d\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6], ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000, ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000, ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000, ((float)(inBuf[51] * 0xFF + inBuf[50]) * inBuf[56]) / 1000, inBuf[54], inBuf[61], inBuf[60]);
					fprintf(fp, "key changed, diff_ms: %d, count: %d, time: %s\n", (diff_us + 500) / 1000, count, ctime(&now));
					for(l=1;l<5;l++) {
						rrBuf[l] = inBuf[l+1];
					}
					fflush(fp);
					print_next_log = 2;
					continue;
				}
				if (inBuf[6] & IRMP_FLAG_REPETITION) {
					count++;
					if (!print_next_log) printf("repetition count: %d\r", count);
				}
				else if (inBuf[6] & IRMP_FLAG_RELEASE) {
					time(&now);
					printf("\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx   delta: %f min_delta: %f max_delta: %f upper_border: %f same key: %d timeout: %d repeat detected: %d\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6], ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000, ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000, ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000, ((float)(inBuf[51] * 0xFF + inBuf[50]) * inBuf[56]) / 1000, inBuf[54], inBuf[61], inBuf[60]);
					printf("++++ release ++++ diff_ms: %d\n", (diff_us + 500) / 1000);
					fprintf(fp, "\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx   delta: %f min_delta: %f max_delta: %f upper_border: %f same key: %d timeout: %d repeat detected: %d\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6], ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000, ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000, ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000, ((float)(inBuf[51] * 0xFF + inBuf[50]) * inBuf[56]) / 1000, inBuf[54], inBuf[61], inBuf[60]);
					fprintf(fp, "++++ release ++++ diff_ms: %d count: %d, time: %s\n", (diff_us + 500) / 1000, count, ctime(&now));
					fflush(fp);
				}
				else if ((inBuf[6] & IRMP_FLAG_ANY) == IRMP_FLAG_NEW) {
					time(&now);
					printf("\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx   delta: %f min_delta: %f max_delta: %f upper_border: %f same key: %d timeout: %d repeat detected: %d\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6], ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000, ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000, ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000, ((float)(inBuf[51] * 0xFF + inBuf[50]) * inBuf[56]) / 1000, inBuf[54], inBuf[61], inBuf[60]);
					printf("new key, diff_ms: %d, count: %d time: %s\n", (diff_us + 500) / 1000, count, ctime(&now));
					fprintf(fp, "\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx   delta: %f min_delta: %f max_delta: %f upper_border: %f same key: %d timeout: %d repeat detected: %d\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6], ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000, ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000, ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000, ((float)(inBuf[51] * 0xFF + inBuf[50]) * inBuf[56]) / 1000, inBuf[54], inBuf[61], inBuf[60]);
					fprintf(fp, "new key, diff_ms: %d, count: %d time: %s\n", (diff_us + 500) / 1000, count, ctime(&now));
					fflush(fp);
					print_next_log = 2;
				}
				else if (inBuf[6] & IRMP_FLAG_FORCE_RELEASE) {
					time(&now);
					printf("\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx   delta: %f min_delta: %f max_delta: %f upper_border: %f same key: %d timeout: %d repeat detected: %d\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6], ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000, ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000, ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000, ((float)(inBuf[51] * 0xFF + inBuf[50]) * inBuf[56]) / 1000, inBuf[54], inBuf[61], inBuf[60]);
					printf("force new key, diff_ms: %d, count: %d, time: %s\n", (diff_us + 500) / 1000, count, ctime(&now));
					fprintf(fp, "\n%02hhx%02hhx%02hhx%02hhx%02hhx%02hhx   delta: %f min_delta: %f max_delta: %f upper_border: %f same key: %d timeout: %d repeat detected: %d\n", inBuf[1],inBuf[3],inBuf[2],inBuf[5],inBuf[4],inBuf[6], ((float)(inBuf[58] * 0xFF + inBuf[57]) * inBuf[56]) / 1000, ((float)(inBuf[53] * 0xFF + inBuf[52]) * inBuf[56]) / 1000, ((float)(inBuf[49] * 0xFF + inBuf[48]) * inBuf[56]) / 1000, ((float)(inBuf[51] * 0xFF + inBuf[50]) * inBuf[56]) / 1000, inBuf[54], inBuf[61], inBuf[60]);
					fprintf(fp, "force new key, diff_ms: %d, count: %d, time: %s\n", (diff_us + 500) / 1000, count, ctime(&now));
					fflush(fp);
					print_next_log = 2;
				}
				if (inBuf[1] == 0x07 && inBuf[3] == 0 && inBuf[2] == 0x15 && inBuf[5] == 0 && inBuf[4] == 0x2a && inBuf[6] == 0x00) { // 070015002a00, stopsequence
					time(&now);
					printf("received stop sequence, closing, time: %s", ctime(&now));
					fprintf(fp, "received stop sequence, closing, time: %s", ctime(&now));
					printf("exit\n");
					fprintf(fp,"exit\n");
					fclose(fp);
					goto exit;
				}
			}

			if (inBuf[0] == REPORT_ID_LOGGING) {
				memcpy(&log_buf[nr][0], &inBuf[1], 63);
				nr++;
				if (nr >= NR)
					nr = nr - NR;
				got_log = 1;
			}

		}
	}

exit:	if (irmpfd >= 0) close(irmpfd);
	return 0;
}
