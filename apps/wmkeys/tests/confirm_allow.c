/*
 * confirm_allow.c -- the broker of the tests: the person always allows
 *
 * Linked in place of confirm.c into tests/wmkeys-broker-test only (the
 * tests have no screen to click on): a grant asked for is allowed for
 * the days asked, secrets given (but to the project "refused"). The
 * broker installed has no such way.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../broker.h"

#include <string.h>

void confirm_grant(GrantAsked *asked, ConfirmDone *done, void *data)
{
	done(asked->days, data);
}

/* secrets for a command: allowed this time only; the project "refused" is refused */
void confirm_run(RunAsked *asked, ConfirmDone *done, void *data)
{
	done(asked->project && strcmp(asked->project, "refused") == 0 ? -1 : 0, data);
}
