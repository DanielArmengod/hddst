#ifndef UNTITLED_TIMESPEC_H
#define UNTITLED_TIMESPEC_H

// struct timespec timespec_add(struct timespec a, struct timespec b);
struct timespec timespec_sub(struct timespec a, struct timespec b);
double tstod(struct timespec t);

#endif //UNTITLED_TIMESPEC_H