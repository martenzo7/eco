#ifndef ECO_TEST_CHECK_H
#define ECO_TEST_CHECK_H

#include <stdio.h>
#include <stdlib.h>

/* Like assert(), but never compiled out. */
#define CHECK(cond)                                                        \
	do {                                                               \
		if (!(cond)) {                                             \
			fprintf(stderr, "%s:%d: failed: %s\n", __FILE__,   \
				__LINE__, #cond);                          \
			exit(1);                                           \
		}                                                          \
	} while (0)

#endif
