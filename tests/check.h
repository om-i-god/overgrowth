/* Shared test helpers: CHECK and a failure counter. */
#pragma once
#include <stdio.h>
#include <stdlib.h>

static int fails;
#define CHECK(cond, ...)                                  \
	do {                                              \
		if (!(cond)) {                            \
			printf("FAIL %s:%d: ", __FILE__, __LINE__); \
			printf(__VA_ARGS__);              \
			printf("\n");                     \
			fails++;                          \
		}                                         \
	} while (0)

#ifndef OG_DATA_DIR
#define OG_DATA_DIR "data"
#endif
