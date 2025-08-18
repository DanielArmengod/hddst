#include "randwalk.h"

void init_randwalk_state(randwalk_state_t *s, int n_bits, size_t upper_limit) {
	s->upper = upper_limit;
	s->key = RANDWALK_FEISTEL_KEY;
	s->n_bits = n_bits;
	s->rounds = RANDWALK_ROUNDS;
}

size_t feistel(randwalk_state_t *s, size_t elem) {
	// Split the input into left and right halves
	int half_bits = s->n_bits / 2;
	size_t mask = (1ULL << half_bits) - 1;

	size_t L = elem >> half_bits;   // Upper half
	size_t R = elem & mask;         // Lower half

	// Feistel rounds
	for (int i = 0; i < s->rounds; i++) {
		// Simple pseudo-random function
		size_t F = (R * 0x5bd1e995 + s->key + i) & mask;

		// Swap and combine
		size_t new_L = R;
		size_t new_R = L ^ F;

		L = new_L;
		R = new_R;
	}

	// Recombine the halves into a single value
	size_t retval = (L << half_bits) | R;
	// If we're out-of-bounds just re-apply "encryption" to the OOB value; will eventually yield an in-bounds value.
	if (retval <= s->upper) {
		return retval;
	}
	return feistel(s, retval);
}
