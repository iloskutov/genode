/*
 * \brief  mmap of a file of a file-system session (no dataspace)
 * \date   2026-12-17
 *
 * MAP_SHARED needs a dataspace and fails, MAP_PRIVATE copies the file
 * content, also at an offset, from a thread other than the main one, and
 * from threads that map sections of one shared file descriptor at once,
 * with O_NONBLOCK as well (which POSIX ignores for regular files).
 */

/*
 * This file is part of the Genode OS framework, which is distributed
 * under the terms of the GNU Affero General Public License version 3.
 */

#include <fcntl.h>
#include <pthread.h>
#include <stdio.h>
#include <string.h>
#include <sys/mman.h>
#include <unistd.h>

enum { SIZE = 4*1024*1024, OFFSET = 8*1024, LENGTH = 2*1024*1024 };

static char const *path = "/fs/file";

static unsigned char pattern(size_t i) { return (unsigned char)(i*7 + i/251); }

static int map_private(char const *who, int flags)
{
	int const fd = open(path, O_RDONLY | flags);
	if (fd < 0) { printf("%s: open failed\n", who); return 1; }

	void *shared = mmap(nullptr, LENGTH, PROT_READ, MAP_SHARED, fd, OFFSET);
	printf("%s: MAP_SHARED %s\n", who, shared == MAP_FAILED ? "failed (expected)" : "mapped");
	if (shared != MAP_FAILED) munmap(shared, LENGTH);

	unsigned char const *p = (unsigned char const *)
		mmap(nullptr, LENGTH, PROT_READ, MAP_PRIVATE, fd, OFFSET);
	if (p == MAP_FAILED) { printf("%s: MAP_PRIVATE failed\n", who); close(fd); return 1; }

	int errors = 0;
	for (size_t i = 0; i < LENGTH; i++)
		if (p[i] != pattern(OFFSET + i)) errors++;
	printf("%s: MAP_PRIVATE %s\n", who, errors ? "wrong content" : "ok");

	munmap((void *)p, LENGTH);
	close(fd);
	return errors ? 1 : 0;
}

static void *thread_fn(void *) { return (void *)(long)map_private("thread", 0); }

enum { THREADS = 4, ROUNDS = 10 };

static int shared_fd = -1;

static void *section_fn(void *arg)
{
	long const id = (long)arg;
	int errors = 0;
	for (unsigned r = 0; r < ROUNDS; r++) {
		size_t const offset = ((id*ROUNDS + r) % ((SIZE - LENGTH)/4096)) * 4096;
		void *shared = mmap(nullptr, LENGTH, PROT_READ, MAP_SHARED, shared_fd, offset);
		if (shared != MAP_FAILED) munmap(shared, LENGTH);
		unsigned char const *p = (unsigned char const *)
			mmap(nullptr, LENGTH, PROT_READ, MAP_PRIVATE, shared_fd, offset);
		if (p == MAP_FAILED) { errors++; continue; }
		for (size_t i = 0; i < LENGTH; i++)
			if (p[i] != pattern(offset + i)) { errors++; break; }
		munmap((void *)p, LENGTH);
	}
	if (errors) printf("threads: %ld: %d of %d sections failed\n", id, errors, (int)ROUNDS);
	return (void *)(long)errors;
}

static int concurrent_sections()
{
	shared_fd = open(path, O_RDONLY | O_NONBLOCK);
	pthread_t t[THREADS];
	for (long i = 0; i < THREADS; i++)
		pthread_create(&t[i], nullptr, section_fn, (void *)i);
	long errors = 0;
	for (unsigned i = 0; i < THREADS; i++) {
		void *result = nullptr;
		pthread_join(t[i], &result);
		errors += (long)result;
	}
	close(shared_fd);
	printf("threads: %d sections of one O_NONBLOCK fd at once %s\n", THREADS*ROUNDS, errors ? "failed" : "ok");
	return errors ? 1 : 0;
}

int main()
{
	int const fd = open(path, O_CREAT | O_RDWR | O_TRUNC, 0644);
	static unsigned char buf[SIZE];
	for (size_t i = 0; i < SIZE; i++) buf[i] = pattern(i);
	if (fd < 0 || write(fd, buf, SIZE) != SIZE) { printf("writing the file failed\n"); return 1; }
	close(fd);

	int failed = map_private("main", 0);
	failed += map_private("main O_NONBLOCK", O_NONBLOCK);

	pthread_t t;
	void *result = nullptr;
	pthread_create(&t, nullptr, thread_fn, nullptr);
	pthread_join(t, &result);
	failed += (int)(long)result;

	failed += concurrent_sections();

	printf("test %s\n", failed ? "failed" : "succeeded");
	return failed;
}
