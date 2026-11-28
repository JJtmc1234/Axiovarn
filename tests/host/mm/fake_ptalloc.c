/* SPDX-License-Identifier: MIT */
#include "fake_ptalloc.h"
#include "fake_phys.h"
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

static uint64_t lo, n;
static uint8_t *state;        /* 0 free, 1 allocated */
static uint64_t live, total, errors, fail_in = UINT64_MAX, hint;

int fake_ptalloc_init(uint64_t base, uint64_t npages)
{
	fake_ptalloc_fini();
	if ((base & (FAKE_PAGE_SIZE - 1)) || !npages)
		return -1;
	for (uint64_t i = 0; i < npages; i++)
		if (!fake_phys_is_backed(base + i * FAKE_PAGE_SIZE))
			return -1;
	state = calloc(npages, 1);
	if (!state)
		return -1;
	lo = base;
	n = npages;
	return 0;
}

void fake_ptalloc_fini(void)
{
	free(state);
	state = NULL;
	lo = n = live = total = errors = hint = 0;
	fail_in = UINT64_MAX;
}

void fake_pt_fail_after(uint64_t k) { fail_in = k; }

uint64_t fake_pt_alloc(void)
{
	if (!state)
		return 0;
	if (fail_in != UINT64_MAX) {
		if (fail_in == 0)
			return 0;
		fail_in--;
	}
	for (uint64_t k = 0; k < n; k++) {
		uint64_t i = (hint + k) % n;
		if (!state[i]) {
			state[i] = 1;
			hint = i + 1;
			live++;
			total++;
			uint64_t phys = lo + i * FAKE_PAGE_SIZE;
			memset(fake_p2v(phys), 0, FAKE_PAGE_SIZE);
			return phys;
		}
	}
	return 0;
}

void fake_pt_free(uint64_t phys)
{
	if (!state)
		return;
	if ((phys & (FAKE_PAGE_SIZE - 1)) || phys < lo || phys >= lo + n * FAKE_PAGE_SIZE) {
		fprintf(stderr, "fake_ptalloc: bad free of phys %#llx\n", (unsigned long long)phys);
		errors++;
		return;
	}
	uint64_t i = (phys - lo) / FAKE_PAGE_SIZE;
	if (!state[i]) {
		fprintf(stderr, "fake_ptalloc: double free of phys %#llx\n", (unsigned long long)phys);
		errors++;
		return;
	}
	state[i] = 0;
	live--;
	memset(fake_p2v(phys), 0xDE, FAKE_PAGE_SIZE);
}

uint64_t fake_pt_live(void) { return live; }
uint64_t fake_pt_total_allocs(void) { return total; }
uint64_t fake_pt_errors(void) { return errors; }
uint64_t fake_pt_leaks(void) { return live; }

int fake_pt_is_allocated(uint64_t phys)
{
	if (!state || (phys & (FAKE_PAGE_SIZE - 1)) || phys < lo || phys >= lo + n * FAKE_PAGE_SIZE)
		return 0;
	return state[(phys - lo) / FAKE_PAGE_SIZE];
}
