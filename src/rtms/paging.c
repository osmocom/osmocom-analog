/* RTMS paging process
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

#include <stdlib.h>
#include <string.h>
#include <../safestring.h>
#include "../liblogging/logging.h"
#include "../libsample/sample.h"
#include "../libmobile/call.h"
#include <osmocom/core/timer.h>
#include <osmocom/cc/message.h>
#include "paging.h"

#define PAGING_TRIES	2
#define PAGING_RETRY	2,0
#define PAGING_TO	10,0

static void paging_timeout(void *data);

rtms_paging_t *create_paging(rtms_paging_t **paging_list_p, int callref, const char *ident)
{
	rtms_paging_t *paging, **paging_p;

	paging = *paging_list_p;
	while (paging) {
		if (!strcmp(paging->ident, ident))
			break;
	}
	if (paging) {
		LOGP(DPAGING, LOGL_NOTICE, "User '%s' busy, because it is currently paged!\n", ident);
		return NULL;
	}

	paging = calloc(1, sizeof(*paging));
	if (!paging) {
		LOGP(DPAGING, LOGL_ERROR, "No memory!\n");
		return NULL;
	}

	paging->paging_list_p = paging_list_p;
	paging->callref = callref;
	my_strlcpy(paging->ident, ident, sizeof(paging->ident));
	paging->tries = PAGING_TRIES;
	osmo_timer_setup(&paging->timer, paging_timeout, paging);

	LOGP(DPAGING, LOGL_DEBUG, "Add user '%s' (callref %d) to paging list.\n", paging->ident, paging->callref);
	paging_p = paging_list_p;
	while (*paging_p)
		paging_p = &((*paging_p)->next);
	*paging_p = paging;

	paging_refresh();

	return paging;
}

void destroy_paging(rtms_paging_t *paging)
{
	rtms_paging_t **paging_p = paging->paging_list_p;

	LOGP(DPAGING, LOGL_DEBUG, "Remove user '%s' (callref %d) from paging list.\n", paging->ident, paging->callref);
	osmo_timer_del(&paging->timer);

	while (*paging_p && *paging_p != paging)
		paging_p = &((*paging_p)->next);
	if (*paging_p) {
		*paging_p = (*paging_p)->next;
		free(*paging_p);
	}

	paging_refresh();
}

rtms_paging_t *get_paging_by_callref(rtms_paging_t **paging_list_p, int callref)
{
	rtms_paging_t *paging;

	paging = *paging_list_p;
	while (paging && paging->callref != callref)
		paging = paging->next;
	return paging;
}

rtms_paging_t *get_paging_by_ident(rtms_paging_t **paging_list_p, const char *ident)
{
	rtms_paging_t *paging;

	paging = *paging_list_p;
	while (paging && !!strcmp(paging->ident, ident))
		paging = paging->next;
	return paging;
}

rtms_paging_t *get_paging(rtms_paging_t **paging_list_p)
{
	rtms_paging_t *paging, **paging_p;

	/* search for next paging without having paging timer running */
	paging_p = paging_list_p;
	while (*paging_p && osmo_timer_pending(&(*paging_p)->timer)) {
		paging_p = &((*paging_p)->next);
	}
	paging = *paging_p;
	if (!paging)
		return NULL;

	/* remove from list */
	*paging_p = paging->next;
	paging->next = NULL;

	LOGP(DPAGING, LOGL_DEBUG, "Get user '%s' (callref %d) from paging list and move to the end.\n", paging->ident, paging->callref);

	/* add to tail */
	paging_p = paging_list_p;
	while (*paging_p)
		paging_p = &((*paging_p)->next);
	*paging_p = paging;

	/* Repeat every paging after PAGING_RETRY. After that, wait PAGING_TO until aborting the call. */
	if (paging->tries > 1)
		osmo_timer_schedule(&paging->timer, PAGING_RETRY);
	else
		osmo_timer_schedule(&paging->timer, PAGING_TO);

	paging_refresh();

	return paging;
}

const char *get_paging_ident(rtms_paging_t *paging)
{
	return paging->ident;
}

/* Timeout handling */
static void paging_timeout(void *data)
{
        rtms_paging_t *paging = data;
	rtms_paging_t **paging_list_p = paging->paging_list_p;

	LOGP(DPAGING, LOGL_DEBUG, "Paging user '%s' (callref %d) has timed out.\n", paging->ident, paging->callref);

	if (--paging->tries == 0) {
		LOGP(DPAGING, LOGL_INFO, "Remove user '%s' (callref %d) from paging, because maximum number of paging tries reached.\n", paging->ident, paging->callref);
		if (paging->callref) {
			/* release call */
			call_up_release(paging->callref, OSMO_CC_ISDN_CAUSE_DEST_OOO);
		}
		destroy_paging(paging);
	}

	rtms_trigger_paging(paging_list_p);
}

