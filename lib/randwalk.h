#ifndef UNTITLED_RANDWALK_H
#define UNTITLED_RANDWALK_H
#include <stdbool.h>
#include <stddef.h>

static const size_t RANDWALK_FEISTEL_KEY = 0x0612cd353e75d3a0;
static const int RANDWALK_ROUNDS = 32;

typedef struct {
	size_t key;
	int n_bits;
	int rounds;
} randwalk_state_t;

size_t feistel(randwalk_state_t *s, size_t elem);
void init_randwalk_state(randwalk_state_t *s, int n_bits);

#endif //UNTITLED_RANDWALK_H