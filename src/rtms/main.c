/* RTMS main
 *
 * (C) 2026 by Andreas Eversberg <jolly@eversberg.eu>
 * All Rights Reserved
 *
 * This program is free software: you can redistribute it and/or modify
 * it under the terms of the GNU General Public License as published by
 * the Free Software Foundation, either version 3 of the License, or
 * (at your option) any later version.
 *
 * This program is distributed in the hope that it will be useful,
 * but WITHOUT ANY WARRANTY; without even the implied warranty of
 * MERCHANTABILITY or FITNESS FOR A PARTICULAR PURPOSE.  See the
 * GNU General Public License for more details.
 *
 * You should have received a copy of the GNU General Public License
 * along with this program.  If not, see <http://www.gnu.org/licenses/>.
 */

#include <stdio.h>
#include <stdint.h>
#include <stdlib.h>
#include <string.h>
#include <errno.h>
#include <math.h>
#include <ctype.h>
#include "../libsample/sample.h"
#include "../liblogging/logging.h"
#include "../libmobile/call.h"
#include "../libmobile/main_mobile.h"
#include "../liboptions/options.h"
#include "rtms.h"
#include "areas.h"

static uint8_t area = 0; /* unset */
static uint8_t booking_in = 33; /* Firenze */
static const char *area_name;
static int power = 0; /* reduced */
static bool remove_0334 = false;
static int metering = 20;
static bool test_silence = false;

void print_help(const char *arg0)
{
	main_mobile_print_help(arg0, "[-A <a><b>] ");
	/*      -                                                                             - */
	printf(" -B --booking-in <a><b> | <city> | list\n");
	printf("        Sepecify booking-in code or city name of that area. (Default = %d)\n", booking_in);
	printf("        Use two digits 'ab' to define generic booking-in area:\n");
	printf("        First digit must be 1,2,3,4. This defines to paging chanel A,B,C,D.\n");
	printf("        Second digit must be 1,2,3. This defines interval code I,II,III.\n");
	printf("        Use 'list' to get a list of all areas and city names of these areas.\n");
	printf(" -A --area <a> | <city> | list\n");
	printf("        Sepecify area number instead of booking-in code. Note that phones may\n");
	printf("        display 'AREA' when they display the booking-in code.\n");
	printf(" -P --power full | reduced\n");
	printf("        Control power level of mobile. 'full' = 10 W, 'reduced' = 1 W.\n");
	printf("        (default = %s)\n", (power) ? "full" : "reduced");
	printf(" -M --metering <seconds> | -<seconds> | 0\n");
	printf("        Send metering pulses every given number of seconds or 0 to turn off.\n");
	printf("        If metering pulses are sent via Osmo-CC interface, pulses are always\n");
	printf("        sent for outgoing calls. This overrides this option.\n");
	printf(" -R --remove-0334 1 | 0\n");
	printf("        Special local numbers like operator or emergency numbers requires to\n");
	printf("        dial the prefix 0334. If this option is '1', the prefix is removed from\n");
	printf("        the dial string, if dialed. Because RTMS does not allow dialing a\n");
	printf("        shorter number than 4 digis, this prefix can be used. (default = %s)\n", (remove_0334) ? "1" : "0");
	printf(" --test-silence\n");
	printf("        Send only silence on all channels. The Italtel MB 45 (S) will stop for\n");
	printf("        a while and tries to decode the broadcast signal. Now it is possible to\n");
	printf("        check the silence on the receiver's out and verify that it tunes\n");
	printf("        correctly. (BF RX)\n");
	main_mobile_print_station_id();
	main_mobile_print_hotkeys();
}

#define OPT_TEST_SILENCE	256

static void add_options(void)
{
	main_mobile_add_options();
	option_add('B', "booking-in", 1);
	option_add('A', "area", 1);
	option_add('P', "power", 1);
	option_add('M', "metering", 1);
	option_add('R', "remove-0334", 1);
	option_add(OPT_TEST_SILENCE, "test-silence", 0);
}

static bool is_booking_in(const char *str) {
	if (str[0] < '0' || str[0] > '9')
		return false;
	if (str[1] < '0' || str[1] > '9')
		return false;
	if (str[2])
		return false;
	return true;
}

static int handle_options(int short_option, int argi, char **argv)
{
	switch (short_option) {
	case 'B':
		if (!strcasecmp(argv[argi], "list")) {
			area_list();
			return 0;
		}

		if (!is_booking_in(argv[argi])) {
			booking_in = booking_in_by_name(argv[argi]);
			if (booking_in == 0) {
				fprintf(stderr, "Invalid booking-in '%s'. Use 'list' to get a list.\n", argv[argi]);
				return -EINVAL;
			}
		} else
			booking_in = atoi(argv[argi]);
		break;
	case 'A':
		if (!strcasecmp(argv[argi], "list")) {
			area_list();
			return 0;
		}

		area = strtoul(argv[argi], NULL, 0);
		if (!area)
			area = area_by_name(argv[argi]);
		if (area == 0) {
			fprintf(stderr, "Invalid booking-in '%s'. Use 'list' to get a list.\n", argv[argi]);
			return -EINVAL;
		}
		area_info(area, &booking_in, &area_name);
		break;
	case 'M':
		metering = atoi(argv[argi]);
		break;
	case 'P':
		if (!strcasecmp(argv[argi], "full")) {
			power = 1;
		} else
		if (!strcasecmp(argv[argi], "reduced")) {
			power = 0;
		} else {
			fprintf(stderr, "Invalid power class '%s'. Use '-h' for help.\n", argv[argi]);
			return -EINVAL;
		}
		break;
	case 'R':
		remove_0334 = (argv[argi][0] == '1');
		break;
	case OPT_TEST_SILENCE:
		test_silence = true;
		break;
	default:
		return main_mobile_handle_options(short_option, argi, argv);
	}

	return 1;
}


static const struct number_lengths number_lengths[] = {
	{ 6, "RTMS number" },
	{ 0, NULL }
};

static const char *number_prefixes[] = {
	"0333xxxxxx",
	"+390333xxxxxx", /* Note: Back then, the '0' in front of the prefix must be dialed even outside Italy. */
	NULL
};

int main(int argc, char *argv[])
{
	int rc, argi;
	const char *station_id = "";
	int i;

	main_mobile_init("0123456789", number_lengths, number_prefixes, NULL, "italy");

	/* handle options / config file */
	add_options();
	rc = options_config_file(argc, argv, "~/.osmocom/analog/rtms.conf", handle_options);
	if (rc < 0)
		return 0;
	argi = options_command_line(argc, argv, handle_options);
	if (argi <= 0)
		return argi;

	if (argi < argc) {
		station_id = argv[argi];
		rc = main_mobile_number_ask(station_id, "station ID");
		if (rc)
			return rc;
	}

	if (!num_kanal) {
		printf("No channel (\"Kanal\") is specified, I suggest channels 192 (conversation) and 197 (paging for mobile subscribers with prefix 7xxxxx) or channels 190 (conversation) and 193 (paging for mobile subscribers with prefix 8xxxxx).\n\n");
		print_help(argv[0]);
		return 0;
	}
	for (i = 0; i < num_kanal; i++) {
		if (!strcasecmp(kanal[i], "list")) {
			rtms_list_channels();
			goto fail;
		}
	}
	if (use_sdr) {
		/* set device */
		for (i = 0; i < num_kanal; i++)
			dsp_device[i] = "sdr";
		num_device = num_kanal;
	}
	if (num_kanal == 1 && num_device == 0)
		num_device = 1; /* device default */
	if (num_kanal != num_device) {
		fprintf(stderr, "You need to specify as many sound devices as you have channels.\n");
		exit(0);
	}

	rc = booking_in_info(booking_in, &area, &area_name);
	if (!rc)
		printf("Selected area belongs to %s.\n", area_name);

	/* inits */
	mf_init(fast_math);
	fm_init(fast_math);
	dsp_init();

	/* SDR always requires emphasis */
	if (use_sdr) {
		do_pre_emphasis = 1;
		do_de_emphasis = 1;
	}

	if (!do_pre_emphasis || !do_de_emphasis)
		warning_box("I strongly recommend to let me do pre- and de-emphasis (options -p -d)!\nUse a transmitter/receiver without emphasis and let me do that!\nBecause supervisory tone between 70 Hz and 104 Hz will not be transmitted by regular radio, use direct input to the PLL of your transmitter (or use SDR).", false);

	/* create transceiver instance */
	for (i = 0; i < num_kanal; i++) {
		rc = rtms_create(kanal[i], dsp_device[i], use_sdr, dsp_samplerate, rx_gain, tx_gain, booking_in, power, remove_0334, do_pre_emphasis, do_de_emphasis, write_rx_wave, write_tx_wave, read_rx_wave, read_tx_wave, loopback, metering, test_silence);
		if (rc < 0) {
			fprintf(stderr, "Failed to create \"Sender\" instance. Quitting!\n");
			goto fail;
		}
		printf("Base station for channel %s ready, please tune transmitter to %.3f MHz and receiver " "to %.3f MHz. (%.3f MHz offset)\n", kanal[i], rtms_kanal2freq(atoi(kanal[i]), 0) / 1e6, rtms_kanal2freq(atoi(kanal[i]), 1) / 1e6, rtms_kanal2freq(atoi(kanal[i]), 2) / 1e6);
		printf("To call phone, switch transmitter (using paging signal) to %.3f MHz.\n", rtms_kanal2freq(19, 0) / 1e6);
	}

	/* check what channels we have */
	bool paging_prefix_7 = false, paging_prefix_8 = false, conversation = false;
	sender_t *sender;
	rtms_t *rtms;
	for (sender = sender_head; sender; sender = sender->next) {
		rtms = (rtms_t *) sender;
		switch (rtms->chan_type) {
		case RTMS_CHAN_PAGING:
			if (rtms->paging_prefix == 7)
				paging_prefix_7 = true;
			if (rtms->paging_prefix == 8)
				paging_prefix_8 = true;
			break;
		case RTMS_CHAN_CONVERSATION:
			conversation = true;
			break;
		}
	}

	if (!paging_prefix_7 && !paging_prefix_8)
		warning_box("There is no paging channel defined. This means that the phone cannot be called! The phone is still able to make an outgoing call, if it was booked in this area.", false);
	if (paging_prefix_7 && !paging_prefix_8)
		warning_box("There is only one paging channel defined for prefix 7. This means that phones with number 7xxxxx can be called only.", false);
	if (!paging_prefix_7 && paging_prefix_8)
		warning_box("There is only one paging channel defined for prefix 8. This means that phones with number 8xxxxx can be called only.", false);
	if (!conversation)
		warning_box("There is no conversation channel defined. This means that the phone can receive calls attempts, but will not be able to find any channel to proceed.\nYou must define at least one conversation channel.", false);

	main_mobile_loop("rtms", &quit, NULL, station_id);

fail:
	/* destroy transceiver instance */
	while(sender_head)
		rtms_destroy(sender_head);

	/* exits */
	main_mobile_exit();
	fm_exit();

	options_free();

	return 0;
}

