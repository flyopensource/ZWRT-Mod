/* SPDX-License-Identifier: GPL-2.0-only */
/*
 * LOID authentication of the slave ONUs: settings, the checks on the OMCI
 * answers and the decision. Nothing here does I/O.
 *
 * The OMCI rules (MEs, attributes, what counts as "not supported", the order
 * of the checks, revoking an unacknowledged success) follow Heroicus
 * ZWRT-G100S-17N3 zwrt-olt omci.rs / daemon.rs (GPL-2.0-only), written anew
 * in C.
 */
#include <string.h>

#include "zte_fttrd.h"

/* OMCI results that mean the ME or the instance is not there */
#define OMCI_RES_NOT_SUPPORTED	2U
#define OMCI_RES_UNKNOWN_ME	4U
#define OMCI_RES_UNKNOWN_INST	5U
#define OMCI_RES_ATTR_FAILED	9U

void fttr_secure_zero(void *p, unsigned int len)
{
	volatile uint8_t *v = p;

	while (len--)
		*v++ = 0;
}

static bool printable(const char *s, size_t max)
{
	size_t n = strlen(s);

	if (n > max)
		return false;
	for (size_t i = 0; i < n; i++)
		if ((unsigned char)s[i] < 0x20U || (unsigned char)s[i] > 0x7eU)
			return false;
	return true;
}

static bool empty(const char *s)
{
	return !s || !s[0];
}

/*
 * Fills the LOID fields of cfg from the uci strings (NULL = option not set).
 * Returns NULL, or why the setting cannot be used; cfg->loid_invalid is set
 * then. A legacy mode ignores every other key.
 */
const char *fttr_loid_parse_cfg(struct fttr_cfg *cfg, const struct fttr_loid_opts *o)
{
	const char *err = NULL;
	unsigned long retry = 0;

	cfg->loid_mode = FTTR_LOID_LEGACY;
	cfg->loid_me = FTTR_LOID_ME_AUTO;
	cfg->loid_profile = FTTR_LOID_PROFILE_CT_FTTR;
	cfg->loid_invalid = false;
	cfg->loid_dup_check = false;
	cfg->loid_pw_set = false;
	cfg->loid_retry_sec = FTTR_LOID_RETRY_DEF;
	fttr_secure_zero(cfg->loid, sizeof(cfg->loid));
	fttr_secure_zero(cfg->loid_pw, sizeof(cfg->loid_pw));

	if (empty(o->auth) || !strcmp(o->auth, "legacy"))
		return NULL;
	if (!strcmp(o->auth, "loid"))
		cfg->loid_mode = FTTR_LOID_ONLY;
	else if (!strcmp(o->auth, "loid_pw"))
		cfg->loid_mode = FTTR_LOID_PW;
	else if (!strcmp(o->auth, "accept_any"))
		cfg->loid_mode = FTTR_LOID_ANY;
	else {
		/* Something was meant to be checked: never open up instead */
		cfg->loid_mode = FTTR_LOID_ONLY;
		err = "unknown loid_auth";
	}

	if (empty(o->me) || !strcmp(o->me, "auto"))
		cfg->loid_me = FTTR_LOID_ME_AUTO;
	else if (!strcmp(o->me, "ctc_65530"))
		cfg->loid_me = FTTR_LOID_ME_CTC;
	else if (!strcmp(o->me, "itu_256"))
		cfg->loid_me = FTTR_LOID_ME_ITU;
	else if (!err)
		err = "unknown loid_me";

	if (empty(o->profile) || !strcmp(o->profile, "ct_fttr"))
		cfg->loid_profile = FTTR_LOID_PROFILE_CT_FTTR;
	else if (!strcmp(o->profile, "custom"))
		cfg->loid_profile = FTTR_LOID_PROFILE_CUSTOM;
	else if (!err)
		err = "unknown loid_profile";

	if (empty(o->dup_check) || !strcmp(o->dup_check, "0"))
		cfg->loid_dup_check = false;
	else if (!strcmp(o->dup_check, "1"))
		cfg->loid_dup_check = true;
	else if (!err)
		err = "loid_dup_check is not 0 or 1";

	if (!empty(o->retry_sec)) {
		size_t n = strlen(o->retry_sec);
		bool digits = n <= 3U;

		for (size_t i = 0; i < n && digits; i++) {
			digits = o->retry_sec[i] >= '0' && o->retry_sec[i] <= '9';
			retry = retry * 10UL + (unsigned long)(o->retry_sec[i] - '0');
		}
		if (digits && retry >= FTTR_LOID_RETRY_MIN && retry <= FTTR_LOID_RETRY_MAX)
			cfg->loid_retry_sec = (uint16_t)retry;
		else if (!err)
			err = "loid_retry_sec is not 5..600";
	}

	if (cfg->loid_profile == FTTR_LOID_PROFILE_CT_FTTR) {
		/* Every ZWRT and stock CT slave reports the same LOID, so a
		 * duplicate check would admit only one of them.
		 */
		cfg->loid_dup_check = false;
		memcpy(cfg->loid, FTTR_CT_FTTR_LOID, sizeof(FTTR_CT_FTTR_LOID) - 1U);
		memcpy(cfg->loid_pw, FTTR_CT_FTTR_LOID_PW, sizeof(FTTR_CT_FTTR_LOID_PW) - 1U);
		cfg->loid_pw_set = true;
	} else {
		const char *l = o->loid ? o->loid : "";
		const char *p = o->password ? o->password : "";

		if (!printable(l, FTTR_LOID_LEN)) {
			if (!err)
				err = "loid is longer than 24 characters or not printable ASCII";
		} else if (!l[0] && cfg->loid_mode != FTTR_LOID_ANY) {
			if (!err)
				err = "loid is empty";
		} else {
			memcpy(cfg->loid, l, strlen(l));
		}
		if (!printable(p, FTTR_LOID_PW_LEN)) {
			if (!err)
				err = "loid_password is longer than 12 characters or not printable ASCII";
		} else {
			memcpy(cfg->loid_pw, p, strlen(p));
			cfg->loid_pw_set = p[0] != '\0';
		}
	}

	if (err) {
		cfg->loid_invalid = true;
		fttr_secure_zero(cfg->loid, sizeof(cfg->loid));
		fttr_secure_zero(cfg->loid_pw, sizeof(cfg->loid_pw));
		cfg->loid_pw_set = false;
	}
	return err;
}

/* Whether slaves admitted under one setting would be admitted under the other.
 * The retry time does not count.
 */
bool fttr_loid_policy_equal(const struct fttr_cfg *a, const struct fttr_cfg *b)
{
	uint8_t diff = 0;

	for (unsigned int i = 0; i < FTTR_LOID_PW_LEN; i++)
		diff |= (uint8_t)(a->loid_pw[i] ^ b->loid_pw[i]);
	return a->loid_mode == b->loid_mode && a->loid_me == b->loid_me &&
	       a->loid_invalid == b->loid_invalid &&
	       a->loid_dup_check == b->loid_dup_check &&
	       !memcmp(a->loid, b->loid, sizeof(a->loid)) && !diff;
}

uint16_t fttr_loid_me_class(uint8_t me)
{
	return me == FTTR_LOID_ME_ITU ? 256U : 65530U;
}

/* LOID, password and status are consecutive attributes: 2..4 or 10..12 */
uint16_t fttr_loid_mask(uint8_t me)
{
	return me == FTTR_LOID_ME_ITU ? 0x0040U : 0x4000U;
}

/*
 * Content of a Baseline GET response for one attribute of n bytes:
 * [0] result, [1..2] mask, [3..3+n) value, then zeros up to [27],
 * [28..29] optional attribute mask, [30..31] execution mask.
 * Returns 1 with the value, 0 when the ONU says plainly that it has no such
 * ME or attribute, -1 for anything else (also a supported attribute it failed
 * to read): only the first two are evidence about the ONU.
 */
int fttr_loid_parse_get(const uint8_t c[32], uint16_t mask, uint8_t *out, unsigned int n)
{
	uint8_t tail = 0;

	if (n == 0U || n > 28U)
		return -1;
	if (c[0] == OMCI_RES_NOT_SUPPORTED || c[0] == OMCI_RES_UNKNOWN_ME ||
	    c[0] == OMCI_RES_UNKNOWN_INST) {
		for (unsigned int i = 1; i < 32U; i++)
			tail |= c[i];
		return tail ? -1 : 0;
	}
	if (c[0] == OMCI_RES_ATTR_FAILED) {
		for (unsigned int i = 1; i < 28U; i++)
			tail |= c[i];
		if (!tail && c[28] == (uint8_t)(mask >> 8) && c[29] == (uint8_t)mask &&
		    !c[30] && !c[31])
			return 0;
		return -1;
	}
	if (c[0] != 0U || c[1] != (uint8_t)(mask >> 8) || c[2] != (uint8_t)mask)
		return -1;
	for (unsigned int i = 3U + n; i < 32U; i++)
		tail |= c[i];
	if (tail)
		return -1;
	memcpy(out, &c[3], n);
	return 1;
}

/* A SET is acknowledged with result 0 and nothing else */
bool fttr_loid_parse_set(const uint8_t c[32])
{
	uint8_t any = 0;

	for (unsigned int i = 0; i < 32U; i++)
		any |= c[i];
	return any == 0U;
}

/* Printable ASCII padded with NULs. out gets the printable part either way. */
bool fttr_loid_check(const uint8_t raw[FTTR_LOID_LEN], char out[FTTR_LOID_LEN + 1])
{
	unsigned int end = 0;
	bool ok = true;

	while (end < FTTR_LOID_LEN && raw[end] >= 0x20U && raw[end] <= 0x7eU) {
		out[end] = (char)raw[end];
		end++;
	}
	out[end] = '\0';
	for (unsigned int i = end; i < FTTR_LOID_LEN; i++)
		if (raw[i])
			ok = false;
	return ok && end > 0U;
}

/* Leading printable ASCII of raw[0..n), NUL terminated; out has n + 1 bytes */
void fttr_printable_part(const uint8_t *raw, unsigned int n, char *out)
{
	unsigned int end = 0;

	while (end < n && raw[end] >= 0x20U && raw[end] <= 0x7eU) {
		out[end] = (char)raw[end];
		end++;
	}
	out[end] = '\0';
}

/* Lower case hex of raw[0..n); out has 2 * n + 1 bytes */
void fttr_hex(const uint8_t *raw, unsigned int n, char *out)
{
	static const char digits[] = "0123456789abcdef";

	for (unsigned int i = 0; i < n; i++) {
		out[2U * i] = digits[raw[i] >> 4];
		out[2U * i + 1U] = digits[raw[i] & 0x0fU];
	}
	out[2U * n] = '\0';
}

/* Constant time: the time taken says nothing about the configured password */
bool fttr_loid_pw_equal(const uint8_t a[FTTR_LOID_PW_LEN], const uint8_t b[FTTR_LOID_PW_LEN])
{
	volatile uint8_t diff = 0;

	for (unsigned int i = 0; i < FTTR_LOID_PW_LEN; i++)
		diff = (uint8_t)(diff | (a[i] ^ b[i]));
	return diff == 0U;
}

/*
 * Status to send: 1 accepted, 2 LOID wrong, 3 password wrong, 4 LOID already
 * in use. loid_ok false (not printable, or data after the padding) is a wrong
 * LOID unless every LOID is accepted.
 */
uint8_t fttr_loid_decide(const struct fttr_cfg *cfg, const uint8_t loid[FTTR_LOID_LEN],
			 bool loid_ok, bool pw_ok, bool duplicate)
{
	if (cfg->loid_invalid)
		return 0U;
	if (cfg->loid_mode == FTTR_LOID_ANY)
		return 1U;
	if (!loid_ok || memcmp(loid, cfg->loid, FTTR_LOID_LEN) != 0)
		return 2U;
	if (cfg->loid_mode == FTTR_LOID_PW && !pw_ok)
		return 3U;
	if (cfg->loid_dup_check && duplicate)
		return 4U;
	return 1U;
}

void fttr_onu_auth_reset(const struct fttr_ctx *ctx, struct fttr_onu *o)
{
	o->auth_state = ctx->cfg.loid_mode == FTTR_LOID_LEGACY ?
			FTTR_AUTH_OPEN : FTTR_AUTH_PENDING;
	o->auth_status = 0U;
	o->auth_me = FTTR_LOID_ME_AUTO;
	o->auth_try_me = FTTR_LOID_ME_AUTO;
	o->auth_unsupp = 0U;
	o->auth_set_val = 0U;
	o->auth_loid_ok = false;
	o->auth_pw_ok = false;
	memset(o->auth_loid, 0, sizeof(o->auth_loid));
	memset(o->loid, 0, sizeof(o->loid));
	o->auth_pw_got = false;
	memset(o->auth_pw, 0, sizeof(o->auth_pw));
	memset(o->loid_pw, 0, sizeof(o->loid_pw));
	o->auth_backoff = ctx->cfg.loid_retry_sec ? ctx->cfg.loid_retry_sec :
			  FTTR_LOID_RETRY_DEF;
	o->auth_retry_mono = 0;
}

const char *fttr_loid_mode_name(uint8_t mode)
{
	switch (mode) {
	case FTTR_LOID_ONLY: return "loid";
	case FTTR_LOID_PW: return "loid_pw";
	case FTTR_LOID_ANY: return "accept_any";
	default: return "legacy";
	}
}

const char *fttr_loid_me_name(uint8_t me)
{
	switch (me) {
	case FTTR_LOID_ME_CTC: return "ctc_65530";
	case FTTR_LOID_ME_ITU: return "itu_256";
	default: return "none";
	}
}

const char *fttr_auth_state_name(uint8_t st)
{
	switch (st) {
	case FTTR_AUTH_PENDING: return "pending";
	case FTTR_AUTH_OK: return "ok";
	case FTTR_AUTH_REJECTED: return "rejected";
	default: return "open";
	}
}

const char *fttr_auth_status_name(uint8_t st)
{
	switch (st) {
	case 1: return "accepted";
	case 2: return "LOID wrong";
	case 3: return "password wrong";
	case 4: return "LOID in use";
	default: return "no decision";
	}
}
