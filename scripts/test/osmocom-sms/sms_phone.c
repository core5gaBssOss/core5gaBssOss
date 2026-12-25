/* SPDX-License-Identifier: GPL-2.0-or-later
 *
 * The SMS part of a phone (scripts/test/sms-in-containers.sh). The state machines of CP and RP (TS 24.011), the headers and
 * the 7-bit alphabet are libosmocore's; this program only connects them to the phone's NAS and builds the TPDUs.
 *
 *   sms_phone <socket> <service centre address>
 *
 * <socket> is the one of the simulated phone (smsSocket): each datagram is one CP message, to and from the network.
 * Input lines: "<number> <text>" sends an SMS. Output lines:
 *   sent <reference> | refused <reference> <RP cause> | failed <reference> | received <number> <text>
 */
#include <osmocom/core/application.h>
#include <osmocom/core/msgb.h>
#include <osmocom/core/select.h>
#include <osmocom/core/talloc.h>
#include <osmocom/gsm/gsm0411_smc.h>
#include <osmocom/gsm/gsm0411_smr.h>
#include <osmocom/gsm/gsm0411_utils.h>
#include <osmocom/gsm/gsm48.h>
#include <osmocom/gsm/gsm_utils.h>
#include <osmocom/gsm/protocol/gsm_04_08.h>
#include <osmocom/gsm/protocol/gsm_04_11.h>

#include <errno.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

#define TI_OF_OTHER_SIDE 8 /* TS 24.007 11.2.3.1.3: the flag of the side that did not start the transaction */

struct transfer {
	struct llist_head list;
	struct gsm411_smc_inst smc;
	struct gsm411_smr_inst smr;
	uint8_t ti;  /* as in what this phone sends */
	uint8_t ref; /* RP message reference */
	bool ours;   /* the phone started it */
	bool connected, reported, over;
	struct osmo_timer_list soon;
};

static LLIST_HEAD(transfers);
static struct osmo_fd nas;
static const char *service_centre;
static uint8_t next_ref;

static void say(const char *what, unsigned int ref, const char *more)
{
	printf("%s %u%s\n", what, ref, more);
	fflush(stdout);
}

static void work_soon(struct transfer *t)
{
	osmo_timer_schedule(&t->soon, 0, 0);
}

/* What must not happen inside a call of the state machines. */
static void work(void *data)
{
	struct transfer *t = data;

	if (t->over) {
		if (t->ours && !t->reported)
			say("failed", t->ref, "");
		gsm411_smr_clear(&t->smr);
		gsm411_smc_clear(&t->smc);
		llist_del(&t->list);
		talloc_free(t);
	} else if (!t->connected) { /* the phone has its NAS connection already */
		t->connected = true;
		gsm411_smc_recv(&t->smc, GSM411_MMSMS_EST_CNF, NULL, 0);
	}
}

static int to_network(struct gsm411_smc_inst *smc, int type, struct msgb *msg, int cp_type)
{
	struct transfer *t = container_of(smc, struct transfer, smc);

	switch (type) {
	case GSM411_MMSMS_EST_REQ:
		work_soon(t);
		break;
	case GSM411_MMSMS_DATA_REQ:
		gsm411_push_cp_header(msg, GSM411_PDISC_SMS, t->ti, cp_type);
		if (write(nas.fd, msg->data, msg->len) != (ssize_t)msg->len)
			perror("to the phone's NAS");
		break;
	case GSM411_MMSMS_REL_REQ:
		t->over = true;
		work_soon(t);
		break;
	}
	if (msg)
		msgb_free(msg);
	return 0;
}

static int cp_to_rp(struct gsm411_smc_inst *smc, int type, struct msgb *msg)
{
	return gsm411_smr_recv(&container_of(smc, struct transfer, smc)->smr, type, msg);
}

static int rp_to_cp(struct gsm411_smr_inst *smr, int type, struct msgb *msg)
{
	return gsm411_smc_send(&container_of(smr, struct transfer, smr)->smc, type, msg);
}

static void print_deliver(const uint8_t *tpdu, size_t len)
{
	char number[32] = "", text[256] = "";
	uint8_t bcd[16], octets;

	if (len < 13 || (tpdu[0] & 3) != GSM340_SMS_DELIVER_SC2MS)
		return;
	octets = (tpdu[1] + 1) / 2;
	if (octets > 10 || len < (size_t)octets + 13)
		return;
	bcd[0] = octets + 1;
	memcpy(bcd + 1, tpdu + 2, octets + 1);
	gsm48_decode_bcd_number2(number, sizeof(number), bcd, octets + 2, 1);
	tpdu += 3 + octets; /* TP-PID TP-DCS TP-SCTS(7) TP-UDL TP-UD */
	if (tpdu[1] == 0)
		gsm_7bit_decode_n(text, sizeof(text), tpdu + 10, tpdu[9]);
	printf("received %s %s\n", number, text);
	fflush(stdout);
}

static int from_rp(struct gsm411_smr_inst *smr, int type, struct msgb *msg)
{
	struct transfer *t = container_of(smr, struct transfer, smr);
	const struct gsm411_rp_hdr *rp =
		msg && msgb_l3(msg) ? (const void *)((struct gsm48_hdr *)msgb_l3(msg))->data : NULL;

	if (type == GSM411_SM_RL_DATA_IND && rp) {
		const uint8_t *end = msg->tail, *at = rp->data;
		struct msgb *ack;

		for (int address = 0; address < 2 && at < end; address++) /* RP-OA, RP-DA */
			at += 1 + *at;
		if (at < end && at + 1 + *at <= end)
			print_deliver(at + 1, *at);
		ack = gsm411_msgb_alloc();
		gsm411_push_rp_header(ack, GSM411_MT_RP_ACK_MO, rp->msg_ref);
		gsm411_smr_send(smr, GSM411_SM_RL_REPORT_REQ, ack);
	} else if (type == GSM411_SM_RL_REPORT_IND && t->ours && !t->reported) {
		t->reported = true;
		if (rp && rp->msg_type == GSM411_MT_RP_ACK_MT) {
			say("sent", t->ref, "");
		} else if (rp && rp->msg_type == GSM411_MT_RP_ERROR_MT) {
			char cause[16];

			snprintf(cause, sizeof(cause), " %u", rp->data[1] & 0x7f);
			say("refused", t->ref, cause);
		} else {
			say("failed", t->ref, "");
		}
	}
	return 0;
}

static struct transfer *new_transfer(bool ours, uint8_t ti)
{
	struct transfer *t = talloc_zero(NULL, struct transfer);

	t->ours = ours;
	t->ti = ti;
	osmo_timer_setup(&t->soon, work, t);
	gsm411_smc_init(&t->smc, ti, 0, cp_to_rp, to_network);
	gsm411_smr_init(&t->smr, ti, 0, from_rp, rp_to_cp);
	llist_add_tail(&t->list, &transfers);
	return t;
}

static struct transfer *transfer_of(uint8_t ti)
{
	struct transfer *t;

	llist_for_each_entry(t, &transfers, list)
		if (t->ti == ti && !t->over)
			return t;
	return NULL;
}

static int from_network(struct osmo_fd *fd, unsigned int what)
{
	struct msgb *msg = gsm411_msgb_alloc();
	ssize_t len = read(fd->fd, msg->data, msgb_tailroom(msg));
	const struct gsm48_hdr *cp = (const void *)msg->data;
	struct transfer *t;
	uint8_t ti;

	(void)what;
	if (len < 2 || (cp->proto_discr & 0xf) != GSM411_PDISC_SMS) {
		fprintf(stderr, "not an SMS message from the network, %zd octets\n", len);
		msgb_free(msg);
		return 0;
	}
	msgb_put(msg, len);
	msg->l3h = msg->data;
	ti = (cp->proto_discr >> 4) ^ TI_OF_OTHER_SIDE;
	t = transfer_of(ti);
	if (t) {
		gsm411_smc_recv(&t->smc, GSM411_MMSMS_DATA_IND, msg, cp->msg_type);
	} else if (cp->msg_type == GSM411_MT_CP_DATA && (ti & TI_OF_OTHER_SIDE)) {
		t = new_transfer(false, ti);
		t->connected = true;
		gsm411_smc_recv(&t->smc, GSM411_MMSMS_EST_IND, msg, cp->msg_type);
	} else {
		fprintf(stderr, "a message of no transfer, type %u\n", cp->msg_type);
	}
	msgb_free(msg);
	return 0;
}

static void send_sms(const char *number, const char *text)
{
	struct msgb *msg = gsm411_msgb_alloc();
	uint8_t address[12], ti = 0;
	uint8_t *length, *septets, *user_data;
	struct transfer *t;
	int octets = 0;

	while (ti < 7 && transfer_of(ti))
		ti++;
	if (ti == 7) {
		printf("busy\n");
		fflush(stdout);
		msgb_free(msg);
		return;
	}
	t = new_transfer(true, ti);
	t->ref = next_ref++;

	msgb_put_u8(msg, 0); /* RP-OA: none */
	length = msgb_put(msg, 0);
	gsm48_encode_bcd_number(address, sizeof(address), 1, service_centre);
	address[1] = 0x91;
	memcpy(msgb_put(msg, address[0] + 1), address, address[0] + 1);
	length = msgb_put(msg, 1);

	msgb_put_u8(msg, GSM340_SMS_SUBMIT_MS2SC); /* no validity period, no status report */
	msgb_put_u8(msg, t->ref);
	octets = gsm340_gen_oa(address, sizeof(address), 1, 1, number);
	memcpy(msgb_put(msg, octets), address, octets);
	msgb_put_u8(msg, GSM340_TP_PID_IMPLICIT);
	msgb_put_u8(msg, 0); /* TP-DCS: the default alphabet */
	septets = msgb_put(msg, 1);
	user_data = msg->tail;
	*septets = gsm_7bit_encode_n(user_data, 140, text, &octets);
	msgb_put(msg, octets);
	*length = msg->tail - length - 1;

	gsm411_push_rp_header(msg, GSM411_MT_RP_DATA_MO, t->ref);
	gsm411_smr_send(&t->smr, GSM411_SM_RL_DATA_REQ, msg);
}

static int from_user(struct osmo_fd *fd, unsigned int what)
{
	static char line[512];
	static size_t have;
	ssize_t got = read(fd->fd, line + have, sizeof(line) - have - 1);
	char *end;

	(void)what;
	if (got <= 0)
		exit(0);
	have += got;
	line[have] = 0;
	while ((end = strchr(line, '\n'))) {
		char *text = strchr(line, ' ');

		*end = 0;
		if (text && text < end) {
			*text = 0;
			send_sms(line, text + 1);
		}
		have -= end + 1 - line;
		memmove(line, end + 1, have + 1);
	}
	return 0;
}

int main(int argc, char **argv)
{
	struct sockaddr_un phone = {.sun_family = AF_UNIX}, own = {.sun_family = AF_UNIX};
	static struct osmo_fd user;
	int s = socket(AF_UNIX, SOCK_DGRAM, 0);

	if (argc != 3 || strlen(argv[1]) > 90) {
		fprintf(stderr, "usage: sms_phone <socket> <service centre address>\n");
		return 2;
	}
	service_centre = argv[2];
	strcpy(phone.sun_path, argv[1]);
	snprintf(own.sun_path, sizeof(own.sun_path), "%s.sms", argv[1]);
	unlink(own.sun_path);
	if (bind(s, (struct sockaddr *)&own, sizeof(own)) || connect(s, (struct sockaddr *)&phone, sizeof(phone))) {
		perror(argv[1]);
		return 1;
	}
	osmo_init_logging2(NULL, NULL);
	osmo_fd_setup(&nas, s, OSMO_FD_READ, from_network, NULL, 0);
	osmo_fd_setup(&user, 0, OSMO_FD_READ, from_user, NULL, 0);
	if (osmo_fd_register(&nas) || osmo_fd_register(&user))
		return 1;
	printf("ready\n");
	fflush(stdout);
	while (true)
		osmo_select_main(0);
}
