#ifndef UNTITLED_RANDWALK_H
#define UNTITLED_RANDWALK_H
#include <stdbool.h>
#include <stddef.h>

const size_t RANDWALK_FEISTEL_KEY = 0x0612cd353e75d3a0;
const int RANDWALK_ROUNDS = 32;

typedef struct {
	size_t upper;
	size_t key;
	int n_bits;
	int rounds;
} randwalk_state_t;

#endif //UNTITLED_RANDWALK_H