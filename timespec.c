#include "timespec.h"
#include <time.h>

struct timespec timespec_sub (struct timespec a, struct timespec b)
{
	struct timespec r;
	r.tv_nsec = a.tv_nsec - b.tv_nsec;

	if (r.tv_nsec < 0) {
		r.tv_nsec += 1000000000;
		a.tv_sec -= 1;
	}
	r.tv_sec = a.tv_sec - b.tv_sec;

	return r;
}

double tstod(struct timespec t) {
	double sec = (double) t.tv_sec;
	double nsec = (double) t.tv_nsec;
	return sec + nsec/1000000000.0;
}
