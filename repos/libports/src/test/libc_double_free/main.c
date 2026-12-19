/*
 * \brief  Test of malloc against a double free in a pthread
 * \date   2026-12-20
 *
 * The entries freed by a pthread wait in a cache of the thread: a second
 * free of the same pointer must not put it there twice, else two later
 * allocations get the same memory.
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <pthread.h>
#include <stdio.h>
#include <stdlib.h>

static void *thread(void *arg)
{
	int *failed = arg;
	unsigned const sizes[] = { 1, 40, 100, 1000, 2000 };

	for (unsigned i = 0; i < sizeof(sizes)/sizeof(sizes[0]); i++) {
		/* volatile: the compiler may drop a malloc whose memory is unused */
		void * volatile p = malloc(sizes[i]);
		free(p);
		free(p);
		void * volatile a = malloc(sizes[i]);
		void * volatile b = malloc(sizes[i]);
		if (a == b) {
			printf("Error: two allocations of %u bytes at %p\n", sizes[i], a);
			*failed = 1;
		}
		free(a);
		free(b);
	}
	return NULL;
}

int main(void)
{
	int failed = 0;
	pthread_t t;
	pthread_create(&t, NULL, thread, &failed);
	pthread_join(t, NULL);
	printf(failed ? "--- test failed ---\n" : "--- test succeeded ---\n");
	return failed;
}
