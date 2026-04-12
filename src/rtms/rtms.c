/* RTMS protocol handling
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
#include "../safestring.h"
#include <errno.h>
#include <time.h>
#include "../libsample/sample.h"
#include "../liblogging/logging.h"
#include "../libmobile/cause.h"
#include "../libmobile/console.h"
#include "../libmobile/call.h"
#include <osmocom/core/utils.h>
#include <osmocom/cc/message.h>
#include "rtms.h"


#define CHAN rtms->sender.kanal

/* Counters and timers */
#define INTER_PAGING_DELAY	1,0		/* Delay between two subsequent pagings */
#define PAGING_DIGIT_DURATION	0.050		/* 50 ms */
#define SEIZE_DURATION		0.210		/* duration of II code */
#define DIGIT_DURATION		0.070		/* 70 ms */
#define FIO_FIR_DURATION	0.150		/* 150 ms */
#define FMS_DURATION		0.150		/* 150 ms */
#define BOOKING_IN_DURATION	0.600		/* 500 ms according to specs, we do a bit longer, due to delay */

#define SEIZE_TO		0,250000	/* Maximum time to wait for digits to be received from mobile (210 ms according to specs) */
#define DIGIT_TO		0,150000	/* Maximum time to wait for digits to be received from mobile (about twice of the digit duration, this is what the phone does when receiving on paging channel) */
#define FIO_FIR_TO		0,200000	/* Maximum time to wait for FIO/FIR to cease from mobile (150 ms according to specs) */
#define IDENT_TO		0,150000+100000	/* Maximum time to wait for IMS/H to be received from mobile (150 ms (pause) + 70 ms according to specs) */
#define FMS_TO			0,200000	/* Maximum time to wait for FMS to cease from mobile (150 ms according to specs) */
#define ALERT_TO		35,0		/* We wait a bit longer than the phone. The phone should release after 30 seconds. */
#define ANSWER_DELAY		0,250000	/* Wait before through-connecting audio when recevied K (answer) */
#define CLEAR_TO		0,700000	/* Maximum time to clear towards mobile */
#define LOS_TO			10,0		/* Time to wait for sub tone to recover */

#define TAXE_DURATION_US	270000		/* 270 ms */
#define TAXE_START       	1,0             /* start metering 1 second after call start */

static const char *rtms_state_name(enum rtms_state state)
{
	static char invalid[16];

	switch (state) {
	case RTMS_STATE_NULL:
		return "(NULL)";
	/* paging channel */
	case RTMS_STATE_PAG_IDLE:
		return "IDLE (paging channel)";
	case RTMS_STATE_PAGING:
		return "PAGING";
	/* conversation channel */
	case RTMS_STATE_CONV_IDLE:
		return "IDLE (conversation channel)";
	case RTMS_STATE_RX_II:
		return "RX II (seize)";
	case RTMS_STATE_RX_IDENT:
		return "RX IDENT";
	case RTMS_STATE_RX_FIO:
		return "RX FIO (outgoing)";
	case RTMS_STATE_RX_FIR:
		return "RX FIR (incoming)";
	case RTMS_STATE_TX_IDENT:
		return "TX IDENT";
	case RTMS_STATE_RX_NUMBER:
		return "RX NUMBER";
	case RTMS_STATE_RX_FMS:
		return "RX FMS (end)";
	case RTMS_STATE_TX_H:
		return "TX H (hold)";
	case RTMS_STATE_RX_K:
		return "RX K (answer)";
	case RTMS_STATE_CONVERSATION:
		return "CONVERSATION";
	case RTMS_STATE_BOOKING_IN:
		return "BOOKING-IN";
	case RTMS_STATE_RX_C:
		return "RX C (release)";
	case RTMS_STATE_TX_C:
		return "TX C (release)";
	}

	sprintf(invalid, "invalid(%d)", state);
	return invalid;
}

static const char *rtms_chan_name(rtms_t *rtms)
{
	switch (rtms->chan_type) {
	case RTMS_CHAN_PAGING:
		return "paging channel";
	case RTMS_CHAN_CONVERSATION:
		return "conversation channel";
	}

	return "<invalid channel type>";
}

static void rtms_display_status(void)
{
	sender_t *sender;
	rtms_t *rtms;

	display_status_start();
	for (sender = sender_head; sender; sender = sender->next) {
		rtms = (rtms_t *) sender;
		display_status_channel(rtms->sender.kanal, rtms_chan_name(rtms), rtms_state_name(rtms->state));
		if (rtms->callref)
			display_status_subscriber(rtms->ident, NULL);
		if (rtms->chan_type == RTMS_CHAN_PAGING) {
			rtms_paging_t *paging = rtms->paging_list;
			while (paging) {
				display_status_subscriber(get_paging_ident(paging), NULL);
				paging = paging->next;
			}
		}
	}
	display_status_end();
}
void paging_refresh(void)
{
	rtms_display_status();
}

static void rtms_new_state(rtms_t *rtms, enum rtms_state new_state)
{
	if (rtms->state == new_state)
		return;
	LOGP_CHAN(DRTMS, LOGL_DEBUG, "State change: %s -> %s\n", rtms_state_name(rtms->state), rtms_state_name(new_state));
	rtms->state = new_state;
	rtms_display_status();
}

/* Convert channel number to frequency number of base station.
   Set 'uplink' to 1 to get frequency of mobile station. */
double rtms_kanal2freq(int channel, int uplink)
{
	double freq = 460.0;

	if (uplink == 2)
		return -10.0 * 1e6;

	freq += channel * 0.025;
	if (uplink)
		freq -= 10.0;

	return freq * 1e6;
}

/* list all channels */
void rtms_list_channels(void)
{
	int c;

	printf("Channels\tType\t\tArea Code\tNumber Prefix\n");
	printf("------------------------------------------------------------------------\n");
	printf("1-192\t\tconversation\tany\t\tany\n");
	for (c = 193; c <= 200; c++)
		printf("%03d (%c)\t\tpaging\t\t%dx\t\t%dxxxxx\n", c, ((c - 1) % 4) + 'A', ((c - 1) % 4) + 1, (c >= 197) ? 7 : 8);
	printf("\n");
}

/* Return repeat digit, if previous digit was the same */
static char get_digit_or_r(const char *number, int index)
{
	int i;
	int last = -1;

	for (i = 0; ; i++) {
		if (last == number[i])
			last = 'R';
		else
			last = number[i];
		if (i == index)
			return last;
	}
	return '\0';
}

static const char *paging_name[8] = { "A/193", "B/194", "C/195", "D/196", "A/197", "B/198", "C/199", "D/200" };
static const char *interval_codes[3] = { "I", "II", "III" };

static void rtms_timeout(void *data);
static void rtms_los_timeout(void *data);
static void rtms_go_paging_idle(rtms_t *rtms);
static void rtms_go_idle(rtms_t *rtms);

/* Create transceiver instance and link to a list. */
int rtms_create(const char *kanal, const char *device, int use_sdr, double samplerate, double rx_gain, double tx_gain, uint8_t booking_in, int power, bool remove_0334, int pre_emphasis, int de_emphasis, const char *write_rx_wave, const char *write_tx_wave, const char *read_rx_wave, const char *read_tx_wave, int loopback, int metering, bool test_silence)
{
	sender_t *sender;
	rtms_t *rtms;
	int channel;
	bool paging = false;
	int prefix = 0;
	int rc;

	if ((booking_in / 10) < 1 || (booking_in / 10) > 4) {
		LOGP(DRTMS, LOGL_ERROR, "First digit of booking-in code ist not 1,2,3,4.\n");
		return -EINVAL;
	}
	if ((booking_in % 10) < 1 || (booking_in % 10) > 3) {
		LOGP(DRTMS, LOGL_ERROR, "Second digit of booking-in code ist not 1,2,3.\n");
		return -EINVAL;
	}

	channel = atoi(kanal);
	if (!(channel >= 1 && channel <= 200)) {
		LOGP(DRTMS, LOGL_ERROR, "Channel number %s invalid, ist must be 1..200.\n", kanal);
		return -EINVAL;
	}
	if (channel >= 193 && channel <= 200) {
		paging = true;
		kanal = paging_name[channel - 193];
	}
	if (channel >= 197 && channel <= 200)
		prefix = 7;
	if (channel >= 193 && channel <= 196)
		prefix = 8;

	if (prefix) {
		/* check if we already have a paging channel for this prefix */
		for (sender = sender_head; sender; sender = sender->next) {
			rtms = (rtms_t *) sender;
			if (rtms->chan_type == RTMS_CHAN_PAGING) {
				if (prefix == rtms->paging_prefix)
					break;
			}
		}
		if (sender) {
			LOGP(DRTMS, LOGL_ERROR, "Only one paging channel may be be defined for prefix %d. You configured channel %s and %s, which refer to the same prefix.\n", prefix, sender->kanal, kanal);
			return -EINVAL;
		}
	}

	/* check if paging channel matches the booking-in area */
	if (paging && ((channel - 193) % 4) + 1 != (booking_in / 10)) {
		LOGP(DRTMS, LOGL_ERROR, "Paging channel %s does not belong to booking-in area %d. It must be chanel %d (for numbers 7xxxxx) or channel %d (for numbers 8xxxxx).\n", kanal, booking_in, booking_in / 10 - 1 + 197, booking_in / 10 - 1 + 193);
		return -ENOMEM;
	}

	rtms = calloc(1, sizeof(rtms_t));
	if (!rtms) {
		LOGP(DRTMS, LOGL_ERROR, "No memory!\n");
		return -ENOMEM;
	}

	LOGP(DRTMS, LOGL_DEBUG, "Creating 'RTMS' instance for Channel = %s 'booking-in' = %d (sample rate %.0f).\n", kanal, booking_in, samplerate);

	/* init general part of transceiver */
	rc = sender_create(&rtms->sender, kanal, rtms_kanal2freq(channel, 0), rtms_kanal2freq(channel, 1), device, use_sdr, samplerate, rx_gain, tx_gain, 0, 0, write_rx_wave, write_tx_wave, read_rx_wave, read_tx_wave, loopback, PAGING_SIGNAL_NONE);
	if (rc < 0) {
		LOGP(DRTMS, LOGL_ERROR, "Failed to init transceiver process!\n");
		goto error;
	}

	rtms->chan_type = (paging) ? RTMS_CHAN_PAGING : RTMS_CHAN_CONVERSATION;
	rtms->paging_prefix = prefix;
	rtms->power = power;
	rtms->remove_0334 = remove_0334;
	rtms->sub_tone = booking_in % 10;
	rtms->metering = metering;
	osmo_timer_setup(&rtms->timer, rtms_timeout, rtms);
	osmo_timer_setup(&rtms->los_timer, rtms_los_timeout, rtms);

	/* init audio processing */
	rc = dsp_init_sender(&rtms->dsp, &rtms->sender, samplerate, paging, test_silence);
	if (rc < 0) {
		LOGP(DRTMS, LOGL_ERROR, "Failed to init audio processing!\n");
		goto error;
	}
	rtms->dsp.pre_emphasis = pre_emphasis;
	rtms->dsp.de_emphasis = de_emphasis;

	if (paging) {
		/* do paging */
		my_strlcpy(rtms->idle_code, interval_codes[(booking_in % 10) - 1], sizeof(rtms->idle_code));
		rtms_go_paging_idle(rtms);
	} else {
		/* go into idle state */
		snprintf(rtms->idle_code, sizeof(rtms->idle_code), "D%d%s", booking_in / 10, (power) ? "" : "R");
		rtms_go_idle(rtms);
	}

	LOGP(DRTMS, LOGL_NOTICE, "Created Channel #%s\n", kanal);
	if (paging)
		LOGP(DRTMS, LOGL_NOTICE, " -> Using Interval code %s\n", rtms->idle_code);
	else
		LOGP(DRTMS, LOGL_NOTICE, " -> Using Idle code %s %s\n", rtms->idle_code, (power) ? "(full power)" : "(reduced power)");

	return 0;

error:
	rtms_destroy(&rtms->sender);

	return rc;
}

/* Destroy transceiver instance and unlink from list. */
void rtms_destroy(sender_t *sender)
{
	rtms_t *rtms = (rtms_t *) sender;

	LOGP(DRTMS, LOGL_DEBUG, "Destroying 'RTMS' instance for Channel = %s.\n", sender->kanal);

	/* Flush paging list. */
	while (rtms->paging_list)
		destroy_paging(rtms->paging_list);

	dsp_cleanup_sender(&rtms->dsp);

	osmo_timer_del(&rtms->timer);
	osmo_timer_del(&rtms->los_timer);

	sender_destroy(&rtms->sender);

	free(rtms);
}

/* Schedule paging of first and subsequent digits from paging list */
static void schedule_paging(rtms_t *rtms, bool first)
{
	rtms_paging_t *paging;
	char digit[2] = "X";

	if (first) {
		if (loopback) {
			sprintf(rtms->paging_id, "012345");
			LOGP_CHAN(DRTMS, LOGL_INFO, "Start paging station id '%s' for loopback test.\n", rtms->paging_id);
		} else {
			paging = get_paging(&rtms->paging_list);
			if (!paging)
				return;
			LOGP_CHAN(DRTMS, LOGL_INFO, "Start paging station id '%s'.\n", paging->ident);
			/* NOTE: The first digit is system specific and is ignored by the phone.
			 * It may equal to the second digit of the phone, but then it will be a repeat digit.
			 * The phone accepts the repeat digit at any position of the paging sequnce.
			 */
			rtms->paging_id[0] = '0';
			my_strlcpy(rtms->paging_id + 1, paging->ident + 1, sizeof(rtms->paging_id) - 1);
		}
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Starting with paging sequence '%s'.\n", rtms->paging_id);
		rtms->digit_index = 0;
		rtms_new_state(rtms, RTMS_STATE_PAGING);
	}

	if (rtms->digit_index == 6) {
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Paging sequence complete, going idle.\n");
		rtms_go_paging_idle(rtms);
		return;
	}

	/* first (control) digit is ignored by mobile phone */
	digit[0] = get_digit_or_r(rtms->paging_id, rtms->digit_index++);
	LOGP_CHAN(DRTMS, LOGL_DEBUG, "Sending paging digit '%s'.\n", digit);
	dsp_set_code(&rtms->dsp, digit, PAGING_DIGIT_DURATION);
}

/* search for callref on all paging channels */
static rtms_paging_t *get_paging_channel_callref(int callref)
{
	sender_t *sender;
	rtms_t *rtms;
	rtms_paging_t *paging;

	for (sender = sender_head; sender; sender = sender->next) {
		rtms = (rtms_t *) sender;
		if (rtms->chan_type == RTMS_CHAN_PAGING) {
			paging = get_paging_by_callref(&rtms->paging_list, callref);
			if (paging)
				return paging;
		}
	}

	return NULL;
}

/* search for paging channel for given prefix */
static rtms_t *get_paging_channel(uint8_t prefix)
{
	sender_t *sender;
	rtms_t *rtms;

	for (sender = sender_head; sender; sender = sender->next) {
		rtms = (rtms_t *) sender;
		if (rtms->chan_type == RTMS_CHAN_PAGING) {
			if (prefix == rtms->paging_prefix)
				return rtms;
		}
	}

	return NULL;
}

/* Enqueue paging order and start timepaging timer. */
static void rtms_page(rtms_t *rtms, int callref, const char *ident)
{
	create_paging(&rtms->paging_list, callref, ident);

	/* Schedule paging now, if no paging is ongoing. */
	if (rtms->state == RTMS_STATE_PAG_IDLE && !osmo_timer_pending(&rtms->timer))
		schedule_paging(rtms, true);
}

/* make paging channel idle. */
static void rtms_go_paging_idle(rtms_t *rtms)
{
	osmo_timer_del(&rtms->timer);

	LOGP_CHAN(DRTMS, LOGL_INFO, "Entering IDLE state on paging channel %s, sending 'Interval code' %s.\n", rtms->sender.kanal, rtms->idle_code);
	rtms->paging_id[0] = '\0'; /* remove paging ID before state change, so status is shown correctly */
	rtms_new_state(rtms, RTMS_STATE_PAG_IDLE);
	dsp_set_mode(&rtms->dsp, DSP_MODE_CODE);
	dsp_set_code(&rtms->dsp, rtms->idle_code, 0);

	/* Block some time until this channel becomes availabel for paging (again). */
	osmo_timer_schedule(&rtms->timer, INTER_PAGING_DELAY);
}

/* turn off channel and return to idle. */
static void rtms_go_idle(rtms_t *rtms)
{
	osmo_timer_del(&rtms->timer);
	osmo_timer_del(&rtms->los_timer);

	LOGP_CHAN(DRTMS, LOGL_INFO, "Entering IDLE state on conversation channel %s, sending %s.\n", rtms->sender.kanal, rtms->idle_code);
	rtms->ident[0] = '\0'; /* remove mobile ID before state change, so status is shown correctly */
	rtms->dialing[0] = '\0'; /* remove dialing before state change, so status is shown correctly */
	rtms->answered = false;
	rtms_new_state(rtms, RTMS_STATE_CONV_IDLE);
	dsp_set_scramber(&rtms->dsp, false);
	dsp_set_mode(&rtms->dsp, DSP_MODE_CODE);
	dsp_set_code(&rtms->dsp, rtms->idle_code, 0);
	if (loopback)
		dsp_set_tone(&rtms->dsp, rtms->sub_tone);
	else
		dsp_set_tone(&rtms->dsp, 0);
}

/* Release connection towards mobile station by sending release digits. */
static void rtms_release(rtms_t *rtms)
{
	osmo_timer_del(&rtms->timer);
	osmo_timer_del(&rtms->los_timer);

	LOGP_CHAN(DRTMS, LOGL_INFO, "Entering release state, sending clear MF code 'C'.\n");
	rtms->ident[0] = '\0'; /* remove mobile ID before state change, so status is shown correctly */
	rtms_new_state(rtms, RTMS_STATE_TX_C);
	dsp_set_mode(&rtms->dsp, DSP_MODE_CODE);
	dsp_set_code(&rtms->dsp, "C", 0);
	osmo_timer_schedule(&rtms->timer, CLEAR_TO);
	if (rtms->callref) {
		LOGP_CHAN(DRTMS, LOGL_ERROR, "There should be no callref when entering release state, please fix!\n");
		rtms->callref = 0;
	}
}

/* Get 'code' (digit) from code receiver. */
void rtms_receive_code(rtms_dsp_t *dsp, const char *code, const char *description, double deviation)
{
	rtms_t *rtms = container_of(dsp, rtms_t, dsp);
	const char *state_name = rtms_state_name(rtms->state);

	if (code)
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received MF code '%s' (%s) in '%s' state. (%.0f Hz deviation)\n", code, description, state_name, deviation);
	else
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received cease of MF code in '%s' state.\n", state_name);

	/* Got release on conversation channel, but not yet releasing? */
	if (code && !strcmp(code, "C") && rtms->state != RTMS_STATE_TX_C && rtms->state != RTMS_STATE_RX_C && rtms->chan_type == RTMS_CHAN_CONVERSATION) {
		LOGP_CHAN(DRTMS, LOGL_INFO, "Received clear MF code '%s', replying.\n", code);
		/* Release call toward upper layer, if any. */
		if (rtms->callref) {
			uint8_t cause = OSMO_CC_ISDN_CAUSE_TEMP_FAILURE;
			if (rtms->state == RTMS_STATE_CONVERSATION)
				cause = OSMO_CC_ISDN_CAUSE_NORM_CALL_CLEAR;
			call_up_release(rtms->callref, cause);
			rtms->callref = 0;
		}
		/* Set timer to wait for C to cease. */
		osmo_timer_schedule(&rtms->timer, CLEAR_TO);
		/* Be sure to change to seignaling mode. */
		dsp_set_mode(&rtms->dsp, DSP_MODE_CODE);
		/* Send code C to confirm. */
		dsp_set_code(&rtms->dsp, "C", 0);
		/* Change state */
		rtms_new_state(rtms, RTMS_STATE_RX_C);
		/* Deactivate los timer */
		osmo_timer_del(&rtms->los_timer);
		return;
	}

	switch (rtms->state) {
	case RTMS_STATE_PAG_IDLE:
	case RTMS_STATE_PAGING:
		if (code && loopback) {
			LOGP_CHAN(DRTMS, LOGL_NOTICE, "Received loopback of MF code '%s' (%s) in on paging channel.\n", code, description);
			break;
		}
		break;
	case RTMS_STATE_CONV_IDLE:
		if (code && loopback) {
			LOGP_CHAN(DRTMS, LOGL_NOTICE, "Received loopback of MF code '%s' (%s) in on conversation channel.\n", code, description);
			LOGP_CHAN(DRTMS, LOGL_NOTICE, " -> Note that codes '1'..'4' refer to 'D1'..'D4' and codes '6'..'9' refer to 'D1R'..'D4R'.\n");
			break;
		}
		if (!code || !!strcmp(code, "II"))
			break;
		LOGP_CHAN(DRTMS, LOGL_INFO, "Received seize MF code '%s' on idle conversation channel.\n", code);
		/* Acknowledge seize code. */
		dsp_set_code(&rtms->dsp, "II", SEIZE_DURATION);
		/* Send sub tone. */
		dsp_set_tone(&rtms->dsp, rtms->sub_tone);
		/* Set timer to wait for SEIZE to cease. */
		osmo_timer_schedule(&rtms->timer, SEIZE_TO);
		/* Set loss timer to wait for sub tone to be (not) received. */
		osmo_timer_schedule(&rtms->los_timer, LOS_TO);
		/* Start digits */
		rtms->digit_index = 0;
		/* Change state */
		rtms_new_state(rtms, RTMS_STATE_RX_II);
		break;
	case RTMS_STATE_RX_II:
	case RTMS_STATE_RX_IDENT:
		if (!code)
			break;
		/* Receive 6 digits. */
		if (rtms->digit_index < 6) {
			if (!(code[0] >= '0' && code[0] <= '9' && code[1] == '\0') && !!strcmp(code, "R")) {
				LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received invalid MF code '%s' (%s) while waiting for digtis, releasing.\n", code, description);
				rtms_release(rtms);
				break;
			}
			LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received MF digit '%s' of identity.\n", code);
			/* Store digit. */
			if (code[0] == 'R' && rtms->digit_index)
				rtms->ident[rtms->digit_index] = rtms->ident[rtms->digit_index - 1];
			else
				rtms->ident[rtms->digit_index] = code[0];
			rtms->ident[++rtms->digit_index] = '\0';
			/* Set timer to wait for next digit. */
			osmo_timer_schedule(&rtms->timer, DIGIT_TO);
			if (rtms->state == RTMS_STATE_RX_II) {
				/* Stop II tone */
				dsp_set_code(&rtms->dsp, NULL, 0);
				/* Change state */
				rtms_new_state(rtms, RTMS_STATE_RX_IDENT);
			}
			break;
		}
		/* Received end of identity. */
		if (!strcmp(code, "FIO")) {
			LOGP_CHAN(DRTMS, LOGL_INFO, "Received complete identity '%s' for outgoing call.\n", rtms->ident);
			/* Acknowledge FIO code. */
			dsp_set_code(&rtms->dsp, "FIO", FIO_FIR_DURATION);
			/* Call type */
			rtms->outgoing = true;
			/* Change state */
			rtms_new_state(rtms, RTMS_STATE_RX_FIO);
		} else if (!strcmp(code, "FIR")) {
			LOGP_CHAN(DRTMS, LOGL_INFO, "Received complete identity '%s' for incoming call.\n", rtms->ident);
			/* Acknowledge FIR code. */
			dsp_set_code(&rtms->dsp, "FIR", FIO_FIR_DURATION);
			/* Call type */
			rtms->outgoing = false;
			/* Change state */
			rtms_new_state(rtms, RTMS_STATE_RX_FIR);
		} else {
			LOGP_CHAN(DRTMS, LOGL_NOTICE, "Received invalid MF code '%s' (%s) while waiting for FIO/FIR, releasing.\n", code, description);
			rtms_release(rtms);
			break;
		}
		/* Set timer to wait for FIO/FIR to cease. */
		osmo_timer_schedule(&rtms->timer, FIO_FIR_TO);
		break;
	case RTMS_STATE_RX_FIO:
	case RTMS_STATE_RX_FIR:
		char digit[2] = "X";
		if (code) {
			LOGP_CHAN(DRTMS, LOGL_NOTICE, "Received MF code '%s' (%s) while waiting for FIO/FIR to cease, releasing.\n", code, description);
			rtms_release(rtms);
			break;
		}
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "FIO code ceased, sending back identity.\n");
		/* Stop timer. */
		osmo_timer_del(&rtms->timer);
		/* Reply first digit. */
		rtms->digit_index = 0;
		digit[0] = get_digit_or_r(rtms->ident, rtms->digit_index++);
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Sending identity digit '%s' toward mobile.\n", digit);
		dsp_set_code(&rtms->dsp, digit, DIGIT_DURATION);
		/* Change state */
		rtms_new_state(rtms, RTMS_STATE_TX_IDENT);
		break;
	case RTMS_STATE_TX_IDENT:
		if (rtms->outgoing) {
			if (!!strcmp(code, "IMS"))
				break;
			LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received start MF code '%s', now expecting dialing digits.\n", code);
			/* Prepare to receive IMS/number */
			rtms->digit_index = 0;
			/* Stop digit tone */
			dsp_set_code(&rtms->dsp, NULL, 0);
			/* Set timer to wait for digit code. */
			osmo_timer_schedule(&rtms->timer, DIGIT_TO);
			/* Change state */
			rtms_new_state(rtms, RTMS_STATE_RX_NUMBER);
		} else {
			rtms_t *rtms_paging;
			rtms_paging_t *paging;
			if (!!strcmp(code, "H"))
				break;
			LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received hold MF code '%s', now holding the incoming call.\n", code);
			/* Check if we were paged. */
			rtms_paging = get_paging_channel(rtms->ident[0] - '0');
			if (!rtms_paging) {
				LOGP_CHAN(DRTMS, LOGL_ERROR, "Received paging reply from mobile '%s' but we do not have a paging channel for this number, releasing.\n", rtms->ident);
				rtms_release(rtms);
				break;
			}
			paging = get_paging_by_ident(&rtms_paging->paging_list, rtms->ident);
			if (!paging) {
				LOGP_CHAN(DRTMS, LOGL_NOTICE, "Received paging reply from mobile '%s' but we did not page it, releasing.\n", rtms->ident);
				rtms_release(rtms);
				break;
			}
			/* Get callref from paging entry and destroy paging. */
			rtms->callref = paging->callref;
			destroy_paging(paging);
			/* Send Hold code. */
			dsp_set_code(&rtms->dsp, "H", 0);
			/* Set timer to wait for H to be received. */
			osmo_timer_schedule(&rtms->timer, ALERT_TO);
			/* Change state */
			rtms_new_state(rtms, RTMS_STATE_TX_H);
			/* Send alerting message up. */
			call_up_alerting(rtms->callref);
		}
		break;
	case RTMS_STATE_RX_NUMBER:
		if (!code)
			break;
		if (!strcmp(code, "FMS")) {
			LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received stop MF code '%s'.\n", code);
			LOGP_CHAN(DRTMS, LOGL_INFO, "Received complete dialing '%s' from phone.\n", rtms->dialing);
			/* Set timer to wait for next digit. */
			osmo_timer_schedule(&rtms->timer, FMS_TO);
			/* Acknowledge FIR code. */
			dsp_set_code(&rtms->dsp, "FMS", FMS_DURATION);
			/* Change state */
			rtms_new_state(rtms, RTMS_STATE_RX_FMS);
			break;
		}
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received MF code '%s' during dialing.\n", code);
		if (!(code[0] >= '0' && code[0] <= '9' && code[1] == '\0') && !!strcmp(code, "R")) {
			LOGP_CHAN(DRTMS, LOGL_NOTICE, "Received invalid MF code '%s' while waiting for digtis, releasing.\n", code);
			rtms_release(rtms);
			break;
		}
		/* Store digit. */
		if (code[0] == 'R' && rtms->digit_index)
			rtms->dialing[rtms->digit_index] = rtms->dialing[rtms->digit_index - 1];
		else
			rtms->dialing[rtms->digit_index] = code[0];
		rtms->dialing[++rtms->digit_index] = '\0';
		/* Set timer to wait for next digit. */
		osmo_timer_schedule(&rtms->timer, DIGIT_TO);
		break;
	case RTMS_STATE_RX_FMS:
		if (code) {
			LOGP_CHAN(DRTMS, LOGL_NOTICE, "Received MF code '%s' (%s) while waiting for FMS to cease, releasing.\n", code, description);
			rtms_release(rtms);
			break;
		}
		if (!strcmp(rtms->dialing, "9999")) {
			LOGP_CHAN(DRTMS, LOGL_DEBUG, "MF code 'FSM' ceased, sending H to acknowledge.\n");
			/* Send Hold code. */
			dsp_set_code(&rtms->dsp, "H", BOOKING_IN_DURATION);
			/* Change state */
			rtms_new_state(rtms, RTMS_STATE_BOOKING_IN);
			/* Put number on console. */
			LOGP_CHAN(DRTMS, LOGL_NOTICE, "Booking-in sequence (\"9999\") received from phone.\n");
			console_inscription(rtms->ident);
			break;
		}
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Stop MF code 'FSM' ceased, connecting audio.\n");
		/* Go into audio mode. */
		dsp_set_mode(&rtms->dsp, DSP_MODE_AUDIO);
		/* Change state */
		rtms_new_state(rtms, RTMS_STATE_CONVERSATION);
		/* Send up setup. */
		const char *numero = rtms->dialing;
		if (rtms->remove_0334 && !strncmp(numero, "0334", 4)) {
			numero += 4;
			LOGP_CHAN(DRTMS, LOGL_INFO, "Remove prefix '0334' and dial '%s'.\n", numero);
		}
		rtms->callref = call_up_setup(rtms->ident, numero, OSMO_CC_NETWORK_RTMS_NONE, "");
		break;
	case RTMS_STATE_TX_H:
		if (code && !strcmp(code, "K")) {
			LOGP_CHAN(DRTMS, LOGL_INFO, "Received answer MF code 'K', mobile has answered.\n");
			/* Set timer to wait for answer signal timeout. */
			osmo_timer_schedule(&rtms->timer, ANSWER_DELAY);
			/* Change state */
			rtms_new_state(rtms, RTMS_STATE_RX_K);
			break;
		}
		break;
	case RTMS_STATE_RX_K:
		break;
	case RTMS_STATE_CONVERSATION:
		break;
	case RTMS_STATE_BOOKING_IN:
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received code MF '%s' (%s) during booking in..\n", code, description);
		break;
	case RTMS_STATE_TX_C:
		if (!code)
			break;
		if (!strcmp(code, "C")) {
			LOGP_CHAN(DRTMS, LOGL_INFO, "Received clear MF code '%s' as a reply, going idle now.\n", code);
			rtms_go_idle(rtms);
			break;
		}
		break;
	case RTMS_STATE_RX_C:
		LOGP_CHAN(DRTMS, LOGL_INFO, "Clear MF code 'C' ceased, going idle now.\n");
		rtms_go_idle(rtms);
		break;
	default:
		LOGP_CHAN(DRTMS, LOGL_ERROR, "Received MF code '%s' (%s) on conversation channel in unknown state '%s'.\n", code, description, state_name);
	}
}

/* Get 'code' (digit) from code receiver. */
void rtms_receive_sub(rtms_dsp_t *dsp, int tone, bool high, double deviation)
{
	rtms_t *rtms = container_of(dsp, rtms_t, dsp);
	const char *state_name = rtms_state_name(rtms->state);

	if (tone)
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received sub tone '%d' in '%s' state. (%.0f Hz deviation)\n", tone, state_name, deviation);
	else
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Received cease of sub tone in '%s' state.\n", state_name);

	switch (rtms->state) {
	case RTMS_STATE_PAG_IDLE:
	case RTMS_STATE_PAGING:
		if (tone && loopback) {
			LOGP_CHAN(DRTMS, LOGL_NOTICE, "Received loopback of sub tone '%d' in on paging channel.\n", tone);
		}
		return;
	default:
		;
	}

	if (tone != rtms->sub_tone) {
		LOGP_CHAN(DRTMS, LOGL_NOTICE, "Lost sub tone.\n");
		osmo_timer_schedule(&rtms->los_timer, LOS_TO);
		/* mute */
		dsp_set_mute(&rtms->dsp, true);
	} else {
		LOGP_CHAN(DRTMS, LOGL_NOTICE, "Detected expected sub tone %d at %s level.\n", tone, (high) ? "high" : "low");
		osmo_timer_del(&rtms->los_timer);
		/* unmute */
		dsp_set_mute(&rtms->dsp, false);
		/* set scrambler */
		dsp_set_scramber(&rtms->dsp, high);
	}
}

/* Sendig digit is complete on conversation channel. */
static void send_code_complete_conversation(rtms_t *rtms)
{
	const char *state_name = rtms_state_name(rtms->state);

	switch (rtms->state) {
	case RTMS_STATE_RX_II:
	case RTMS_STATE_RX_FIO:
	case RTMS_STATE_RX_FIR:
	case RTMS_STATE_RX_FMS:
	case RTMS_STATE_TX_C:
		/* ignore end of codes */
		break;
	case RTMS_STATE_TX_IDENT:
		if (rtms->digit_index < 6) {
			char digit[2] = "X";
			/* Reply next digit. */
			digit[0] = get_digit_or_r(rtms->ident, rtms->digit_index++);
			LOGP_CHAN(DRTMS, LOGL_DEBUG, "Sending identity digit '%s' toward mobile.\n", digit);
			dsp_set_code(&rtms->dsp, digit, DIGIT_DURATION);
			break;
		} else {
			/* Set timer to wait for H code. */
			osmo_timer_schedule(&rtms->timer, IDENT_TO);
		}
		break;
	case RTMS_STATE_BOOKING_IN:
		LOGP_CHAN(DRTMS, LOGL_NOTICE, "Phone did not release after sending hold code 'H' during booking-in, relasing.\n");
		rtms_release(rtms);
		break;
	default:
		LOGP_CHAN(DRTMS, LOGL_ERROR, "Received code completion in unhandled state state '%s'.\n", state_name);
		break;
	}
}

/* Sendig digit is complete. */
void rtms_send_code_complete(rtms_dsp_t *dsp)
{
	rtms_t *rtms = container_of(dsp, rtms_t, dsp);

	switch (rtms->chan_type) {
	case RTMS_CHAN_PAGING:
		/* Schedule next digit or we are done. */
		schedule_paging(rtms, false);
		break;
	case RTMS_CHAN_CONVERSATION:
		send_code_complete_conversation(rtms);
		break;
	}
}

/* Timeout handling */
static void rtms_timeout(void *data)
{
	rtms_t *rtms = data;
	int to_sec, to_usec;

	switch (rtms->state) {
	case RTMS_STATE_PAG_IDLE:
		LOGP_CHAN(DRTMS, LOGL_DEBUG, "Inter paging timer expired, now check for pending pagings.\n");
		/* Schedule next paging sequence, if any. */
		schedule_paging(rtms, true);
		break;
	case RTMS_STATE_TX_C:
		LOGP_CHAN(DRTMS, LOGL_NOTICE, "Clear MF code 'C' was not replied by mobile, going idle now.\n");
		rtms_go_idle(rtms);
		break;
	case RTMS_STATE_RX_C:
		LOGP_CHAN(DRTMS, LOGL_NOTICE, "Clear MF code 'C' did not cease by mobile, going idle anyway.\n");
		rtms_go_idle(rtms);
		break;
	case RTMS_STATE_RX_II:
		LOGP_CHAN(DRTMS, LOGL_NOTICE, "Digits were not received after receiving seize from mobile, releasing.\n");
		rtms_release(rtms);
		break;
	case RTMS_STATE_RX_IDENT:
	case RTMS_STATE_RX_FIO:
	case RTMS_STATE_RX_FIR:
	case RTMS_STATE_RX_NUMBER:
		LOGP_CHAN(DRTMS, LOGL_NOTICE, "Digit was not received from mobile, releasing.\n");
		rtms_release(rtms);
		break;
	case RTMS_STATE_TX_H:
		LOGP_CHAN(DRTMS, LOGL_NOTICE, "Answer MF code 'K' was not received from mobile, releasing.\n");
		call_up_release(rtms->callref, OSMO_CC_ISDN_CAUSE_USER_ALERTING_NA);
		rtms_release(rtms);
		break;
	case RTMS_STATE_RX_K:
		/* Go into audio mode. */
		dsp_set_mode(&rtms->dsp, DSP_MODE_AUDIO);
		/* Change state */
		rtms_new_state(rtms, RTMS_STATE_CONVERSATION);
		/* Send answer message up. */
		call_up_answer(rtms->callref, rtms->ident);
		break;
	case RTMS_STATE_CONVERSATION:
		switch (dsp_get_mode(&rtms->dsp)) {
		case DSP_MODE_AUDIO:
			/* turn on merting pulse */
			dsp_set_mode(&rtms->dsp, DSP_MODE_AUDIO_METER);
			osmo_timer_schedule(&rtms->timer, 0, TAXE_DURATION_US);
			break;
		case DSP_MODE_AUDIO_METER:
			/* turn off and wait given seconds for next metering cycle */
			dsp_set_mode(&rtms->dsp, DSP_MODE_AUDIO);
			/* if metering has been disabled due to disconnect (must be at least 1s) */
			if (!rtms->metering_tv.tv_sec)
				break;
			to_sec = rtms->metering_tv.tv_sec;
			to_usec = rtms->metering_tv.tv_usec - TAXE_DURATION_US;
			if (to_usec < 0) {
				to_usec += 1000000;
				to_sec--;
			}
			osmo_timer_schedule(&rtms->timer, to_sec, to_usec);
			break;
		default:
			break;
		}
		break;
	default:
		break;
	}
}

void rtms_trigger_paging(rtms_paging_t **paging_list_p)
{
	rtms_t *rtms = container_of(paging_list_p, rtms_t, paging_list);

	/* Schedule paging now, if no paging is ongoing. */
	if (rtms->state == RTMS_STATE_PAG_IDLE && !osmo_timer_pending(&rtms->timer))
		schedule_paging(rtms, true);
}

static void rtms_los_timeout(void *data)
{
	rtms_t *rtms = data;

	LOGP_CHAN(DRTMS, LOGL_NOTICE, "Timeout receiving sub tone, releasing.\n");
	/* Release call toward upper layer, if any. */
	if (rtms->callref) {
		call_up_release(rtms->callref, OSMO_CC_ISDN_CAUSE_TEMP_FAILURE);
		rtms->callref = 0;
	}
	/* Release towards mobile. */
	rtms_release(rtms);
}

/* Call control starts call towards mobile station. */
int call_down_setup(int callref, const char __attribute__((unused)) *caller_id, enum number_type __attribute__((unused)) caller_type, const char *dialing)
{
	sender_t *sender;
	rtms_t *rtms, *rtms_paging, *rtms_conversation = NULL;
	bool is_conv_idle = false;

	/* 1. check if given number is already in a call, return BUSY */
	for (sender = sender_head; sender; sender = sender->next) {
		rtms = (rtms_t *) sender;
		if (rtms->callref && !strcmp(rtms->ident, dialing))
			break;
	}
	if (sender) {
		LOGP(DRTMS, LOGL_NOTICE, "Outgoing call to busy number (phone on a conversation channel), rejecting!\n");
		return -CAUSE_BUSY;
	}

	/* 2. check if there is a free converation channel */
	for (sender = sender_head; sender; sender = sender->next) {
		rtms = (rtms_t *) sender;
		if (rtms->chan_type == RTMS_CHAN_CONVERSATION) {
			rtms_conversation = rtms;
			if (rtms->state == RTMS_STATE_CONV_IDLE)
				is_conv_idle = true;
		}
	}
	if (!rtms_conversation) {
		LOGP(DRTMS, LOGL_NOTICE, "Outgoing call, but there is no converation channel configured, rejecting!\n");
		return -CAUSE_RESOURCE_UNAVAIL;
	}
	if (!is_conv_idle) {
		LOGP(DRTMS, LOGL_NOTICE, "Outgoing call, but no free converation channel available, rejecting!\n");
		return -CAUSE_NOCHANNEL;
	}

	/* 3. get the paging channel */
	rtms_paging = get_paging_channel(dialing[0] - '0');
	if (!rtms_paging) {
		LOGP(DRTMS, LOGL_NOTICE, "Outgoing call, but no paging channel for mobile number beginning with '%c', rejecting!\n", dialing[0]);
		return -OSMO_CC_ISDN_CAUSE_RESOURCE_UNAVAIL;
	}
	if (get_paging_by_ident(&rtms_paging->paging_list, dialing)) {
		LOGP(DRTMS, LOGL_NOTICE, "Outgoing call to busy number (phone is already beeing paged), rejecting!\n");
		return -CAUSE_BUSY;
	}

	LOGP_CHAN(DRTMS, LOGL_INFO, "Call to mobile station, paging station id '%s'\n", dialing);

	/* 4. trying to page mobile station */
	rtms_page(rtms_paging, callref, dialing);

	return 0;
}

void call_down_answer(int callref, struct timeval *tv_meter)
{
	sender_t *sender;
	rtms_t *rtms;

	LOGP(DRTMS, LOGL_INFO, "Call has been answered by network.\n");

	for (sender = sender_head; sender; sender = sender->next) {
		rtms = (rtms_t *) sender;
		if (rtms->callref == callref)
			break;
	}
	if (!sender) {
		LOGP(DRTMS, LOGL_NOTICE, "Incoming answer, but no callref!\n");
		return;
	}

	rtms->answered = true;

	/* At least one second! */
	if (tv_meter->tv_sec) {
		LOGP(DRTMS, LOGL_INFO, "Network starts metering pulses every %lu.%03lu seconds.\n", tv_meter->tv_sec, tv_meter->tv_usec / 1000);
		memcpy(&rtms->metering_tv, tv_meter, sizeof(rtms->metering_tv));
		osmo_timer_schedule(&rtms->timer, TAXE_START);
	} else if (rtms->metering > 0) {
		/* start metering pulses if enabled (mobile origninating call) */
		LOGP(DRTMS, LOGL_INFO, "Command line options starts metering pulses every %d seconds.\n", abs(rtms->metering));
		rtms->metering_tv.tv_sec = rtms->metering;
		rtms->metering_tv.tv_usec = 0;
		osmo_timer_schedule(&rtms->timer, TAXE_START);
	}
}

/* Call control sends disconnect (with tones).
 * An active call stays active, so tones and annoucements can be received
 * by mobile station.
 */
static void _call_release(int callref, int cause, bool disconnect)
{
	sender_t *sender;
	rtms_paging_t *paging = NULL;
	rtms_t *rtms;

	LOGP(DRTMS, LOGL_INFO, "Call has been %s by network.\n", (disconnect) ? "disconnected" : "released");

	/* Check if there is a call on a channel. */
	for (sender = sender_head; sender; sender = sender->next) {
		rtms = (rtms_t *) sender;
		if (rtms->callref == callref)
			break;
	}
	if (!sender) {
		/* No conversation channel has this call, we ask the paging list. */
		paging = get_paging_channel_callref(callref);
		if (!paging) {
			/* Check if there is a call beeing paged. */
			LOGP(DRTMS, LOGL_NOTICE, "Outgoing disconnect, but no callref on any conversation channel and on any paging channel!\n");
			call_up_release(callref, CAUSE_INVALCALLREF);
			return;
		}
		/* Remove paging and confirm release. */
		LOGP_CHAN(DRTMS, LOGL_NOTICE, "Outgoing disconnect, during paging, releasing!\n");
		destroy_paging(paging);
		call_up_release(callref, cause);
		return;
	}

	/* Keep call active when the outgoing call has not yet been answered. */
	if (disconnect && rtms->state == RTMS_STATE_CONVERSATION && rtms->outgoing && !rtms->answered) {
		LOGP(DRTMS, LOGL_DEBUG, "Keep call, when hearing anouncement.\n");
		/* stop metering */
		rtms->metering_tv.tv_sec = 0;
		rtms->metering_tv.tv_usec = 0;
		return;
	}

	LOGP_CHAN(DRTMS, LOGL_NOTICE, "Outgoing %s, during call setup, releasing!\n", (disconnect) ? "disconnect" : "release");

	if (rtms->state == RTMS_STATE_CONVERSATION)
		warning_box("Be sure to hangup the phone or it will not receive any next call.", false);

	rtms->callref = 0;
	rtms_release(rtms);

	if (disconnect)
		call_up_release(callref, cause);

}

/* Call control releases call toward mobile station. */
void call_down_disconnect(int callref, int cause)
{
	_call_release(callref, cause, true);
}

void call_down_release(int callref, int cause)
{
	_call_release(callref, cause, false);
}

void dump_info(void) {}

