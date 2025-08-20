#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "randwalk.h"

// Usage: feistel_test_single <nbits> <number>
int main(int argc, char **argv) {
	int nbits = strtol(argv[1], NULL, 10);
	size_t number = strtol(argv[2], NULL, 10);
	assert(number < (1<<nbits));
	randwalk_state_t state;
	init_randwalk_state(&state, nbits);
	size_t r = feistel(&state, number);
	printf("%4zx\t%4zx\n", number, r);
}