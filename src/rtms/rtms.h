#include "../libfsk/fsk.h"
#include "../libmobile/sender.h"
#include <osmocom/core/timer.h>
#include "paging.h"
#include "dsp.h"

/* channel types */
enum rtms_channel {
	RTMS_CHAN_PAGING,	/* paging channel */
	RTMS_CHAN_CONVERSATION,	/* traffic channel */
};

/* current state of b-netz sender */
enum rtms_state {
	RTMS_STATE_NULL = 0,
	/* paging channel */
	RTMS_STATE_PAG_IDLE,	/* sending idle sequence on paging channel */
	RTMS_STATE_PAGING,	/* sending paging sequence */
	/* conversation channel */
	RTMS_STATE_CONV_IDLE,	/* sending idle sequence on conversation channel */
	RTMS_STATE_RX_II,	/* mobile is seizing channel, waiting to cease */
	RTMS_STATE_RX_IDENT,	/* receiving identity form mobile, waiting for completion */
	RTMS_STATE_RX_FIO,	/* receiving fine messaggio, waiting to cease */
	RTMS_STATE_RX_FIR,	/* receiving fine messaggio, waiting to cease */
	RTMS_STATE_TX_IDENT,	/* echo back identity to mobile */
	RTMS_STATE_RX_NUMBER,	/* receiving number, waiting for completion */
	RTMS_STATE_RX_FMS,	/* receiving fine messaggio, waiting to cease */
	RTMS_STATE_TX_H,	/* sending code 'H' while ringing */
	RTMS_STATE_RX_K,	/* receiving answer signal, waiting to cease */
	RTMS_STATE_CONVERSATION,/* active call */
	RTMS_STATE_BOOKING_IN,	/* after 9999 has been received */
	RTMS_STATE_RX_C,	/* receiving clearing signal, waiting to cease */
	RTMS_STATE_TX_C,	/* sending clearing signal, waiting for reply */
};

/* instance of rtms sender */
typedef struct rtms {
	sender_t		sender;

	/* system info */
	enum rtms_channel	chan_type;		/* paging/conversation channel */
	uint8_t			paging_prefix;		/* prefix (integer) of mobile number that the paging channel belongs to */
	int			power;			/* 0 = reduces, 1 = full */
	bool			remove_0334;		/* if true, the prefix 0334 is removed */
	char			idle_code[4];		/* what is transmitted when idle */
	int			sub_tone;		/* sub tone to use on this channel */
	int			metering;		/* use metering pulses in seconds 0 = off, < 0 = force */
	struct timeval		metering_tv;		/* time to repeat metering pulse (current call) */

	/* all rtms states */
	enum rtms_state		state;			/* main state of channel */
	bool			outgoing, answered;	/* extra states for an active conversation */
	rtms_paging_t		*paging_list;		/* list of paging subscribers */
	char			paging_id[7];		/* current sequence beeing paged */
	int			digit_index;		/* current digit */
	int			callref;		/* call reference, if transceiver is an occupied conversation channel */
	char			ident[7];		/* caller id */
	char			dialing[7];		/* dialed number */
	struct osmo_timer_list	timer;			/* various call control timers */
	struct osmo_timer_list	los_timer;		/* detect loss of sub tone */

	/* display measurements */

	/* dsp */
	rtms_dsp_t		dsp;

} rtms_t;

double rtms_kanal2freq(int channel, int uplink);
void rtms_list_channels(void);
int rtms_create(const char *kanal, const char *device, int use_sdr, double samplerate, double rx_gain, double tx_gain, uint8_t booking_in, int power, bool remove_0334, int pre_emphasis, int de_emphasis, const char *write_rx_wave, const char *write_tx_wave, const char *read_rx_wave, const char *read_tx_wave, int loopback, int metering, bool test_silence);
void rtms_destroy(sender_t *sender);
void rtms_receive_code(rtms_dsp_t *dsp, const char *code, const char *description, double deviation);
void rtms_receive_sub(rtms_dsp_t *dsp, int tone, bool high, double deviation);
void rtms_send_code_complete(rtms_dsp_t *dsp);

