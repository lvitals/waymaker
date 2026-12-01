/*
 * fakepasswd.c -- passwd as test_accounts sees it: the current password is
 * "old", a new one shorter than four letters is refused (asked again), the
 * two new ones must match. Nothing of the system is touched.
 *
 * SPDX-License-Identifier: GPL-3.0-or-later
 */
#include <stdio.h>
#include <string.h>

#define MIN_LENGTH 4
#define TRIES 3

static void ask(const char *prompt, char *line, size_t size)
{
	fputs(prompt, stdout);
	fflush(stdout);
	if (fgets(line, (int)size, stdin) == NULL)
		line[0] = 0;
	line[strcspn(line, "\n")] = 0;
}

int main(void)
{
	char current[128], fresh[128], again[128];
	int i;

	printf("Changing password for test.\n");
	ask("Current password: ", current, sizeof(current));
	if (strcmp(current, "old") != 0) {
		printf("passwd: Authentication token manipulation error\npasswd: password unchanged\n");
		return 1;
	}
	for (i = 0; i < TRIES; i++) {
		ask("New password: ", fresh, sizeof(fresh));
		if (strlen(fresh) >= MIN_LENGTH)
			break;
		printf("BAD PASSWORD: The password is shorter than %d characters\n", MIN_LENGTH);
	}
	if (i == TRIES)
		return 1;
	ask("Retype new password: ", again, sizeof(again));
	if (strcmp(fresh, again) != 0) {
		printf("Sorry, passwords do not match.\npasswd: password unchanged\n");
		return 1;
	}
	printf("passwd: password updated successfully\n");
	return 0;
}
