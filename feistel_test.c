#include <assert.h>
#include <stdio.h>
#include <stdlib.h>
#include "randwalk.h"

// Usage: feistel_test <nbits>
int main(int argc, char **argv) {
	int nbits = strtol(argv[1], NULL, 10);
	randwalk_state_t state;
	init_randwalk_state(&state, nbits);
	for (size_t i = 0; i < 1<<nbits; ++i) {
		size_t r = feistel(&state, i);
		printf("%4zx\t%4zx\n",i ,r);
	}
}