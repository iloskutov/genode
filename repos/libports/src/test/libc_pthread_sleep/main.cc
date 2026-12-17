/*
 * \brief  Stress test of timed sleeps of pthreads while threads come and go
 * \author Ivan Loskutov
 * \date   2026-12-15
 *
 * The pattern of a daemon that retries a missing service: a pthread sleeps
 * 100 ms, starts a thread, waits for its end in sleeps of 10 ms, and joins
 * it, over and over. The started thread sleeps a little and ends. The main
 * thread checks every second that the loop makes progress, and fails when
 * it stood still for 'stall_s' seconds: a timeout of a sleep that never
 * fired. After 'rounds' rounds, the test succeeds.
 *
 * Both threads start sleeping at the same time: the first timeouts of a
 * process set up the timeout framework of its timer connection.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>
#include <unistd.h>


static unsigned volatile rounds_done;
static bool     volatile child_done;

static void *child(void *)
{
	usleep(2*1000);
	child_done = true;
	return nullptr;
}

static void *retry_loop(void *)
{
	for (;;) {
		usleep(100*1000);

		child_done = false;
		pthread_t t;
		if (pthread_create(&t, nullptr, child, nullptr)) {
			printf("Error: pthread_create failed\n");
			exit(1);
		}
		while (!child_done)
			usleep(10*1000);
		pthread_join(t, nullptr);

		rounds_done = rounds_done + 1;
	}
	return nullptr;
}

int main(int argc, char **argv)
{
	unsigned const rounds  = argc > 1 ? unsigned(atoi(argv[1])) : 3000;
	unsigned const stall_s = 5;

	pthread_t t;
	pthread_create(&t, nullptr, retry_loop, nullptr);

	unsigned last = 0, still_s = 0;
	for (unsigned s = 0; ; s++) {
		sleep(1);
		unsigned const now = rounds_done;
		if (now >= rounds) {
			printf("%u rounds done\n", now);
			return 0;
		}
		still_s = now == last ? still_s + 1 : 0;
		if (still_s == stall_s) {
			printf("Error: stalled after %u rounds\n", now);
			return 1;
		}
		if (s % 10 == 0)
			printf("%u rounds after %u s\n", now, s);
		last = now;
	}
}
