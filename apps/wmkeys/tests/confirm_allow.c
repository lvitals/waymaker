/*
 * confirm_allow.c -- the broker of the tests: the person always allows
 *
 * Linked in place of confirm.c into tests/wmkeys-broker-test only (the
 * tests have no screen to click on): a grant asked for is allowed for
 * the days asked, secrets given (but to the project "refused"), a
 * backup's passphrase typed (the tests' own). The broker installed has
 * no such way.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include "../broker.h"

#include <sodium.h>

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

/* a backup's passphrase: the tests' own; one that does not open it, refused */
void confirm_passphrase(BackupAsked *asked, PassphraseDone *done, void *data)
{
	(void)asked;
	if (!done("correct horse battery staple", data))
		done(NULL, data);
}

void confirm_backup_cost(unsigned long long *ops, size_t *mem)
{
	*ops = crypto_pwhash_OPSLIMIT_MIN;
	*mem = crypto_pwhash_MEMLIMIT_MIN;
}
