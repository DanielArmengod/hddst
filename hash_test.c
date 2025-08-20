#include "hash.h"

#include <stdio.h>
#include <stdlib.h>

// Usage: hash_test <number>
// Useful to run as
// for i in {0..10000}; do ./hash_test $i; done | cut -f2 | sort -n
int main(int argc, char **argv) {
	size_t number = strtol(argv[1], NULL, 10);
	uint32_t r = ejb_hash((char*) &number, sizeof(number));
	printf("%zu\t%u\n", number, r);
}