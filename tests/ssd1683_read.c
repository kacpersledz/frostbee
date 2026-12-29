// SPDX-License-Identifier: MIT
#include <assert.h>
#include <stdbool.h>
#include <stdint.h>

enum { SDA, SCK, CS, DC };
enum scenario { GOOD, LOW, HIGH, UNSTABLE, STUCK, CONFLICT };
static enum scenario mode;
static bool pins[4], out;
static unsigned transaction, clocks, resets;
static uint8_t sent;
static const unsigned ops[] = {0x2f, 0x2d, 0x2e, 0x1b};
static const unsigned sizes[] = {1, 8, 10, 1};

static void drive(bool enable)
{
	if (enable)
		assert(pins[CS] && !pins[SCK] && !pins[DC]);
	else if (!pins[CS])
		assert(clocks == 8 && pins[SCK] && !pins[DC]);
	out = enable;
}

static void line(unsigned pin, bool high)
{
	if (pin == SDA)
		assert(out && !pins[SCK] && !pins[CS]);
	if (pin == CS && !high) {
		assert(out && !pins[DC] && pins[CS]);
		clocks = sent = 0;
	}
	if (pin == SCK && high) {
		assert(!pins[CS] && !pins[SCK]);
		assert(pins[DC] == (clocks >= 8));
		assert(out == (clocks < 8 || transaction == 16));
		if (out)
			sent = (sent << 1) | pins[SDA];
		++clocks;
	}
	if (pin == SCK && !high && clocks == 8)
		assert(pins[DC] && out == (transaction == 16));
	if (pin == CS && high && mode != CONFLICT) {
		unsigned index = transaction % 8 / 2;
		assert(!pins[SCK] && transaction <= 16);
		assert(sent == (transaction == 16 ? 3 : ops[index]));
		assert(clocks == (transaction == 16 ? 16 : 8 + sizes[index] * 8));
		++transaction;
	}
	if (clocks == 8 && pin == DC && high && transaction == 16)
		assert(sent == 0x10);
	pins[pin] = high;
}

static bool sample(void)
{
	if (out)
		return pins[SDA] ^ (mode == CONFLICT);
	assert(pins[SCK] && pins[DC] && !pins[CS]);
	if (mode == LOW || mode == HIGH)
		return mode == HIGH;
	unsigned byte = transaction % 8 < 2 ? 1 : 0xa5;
	if (mode == UNSTABLE && transaction == 10)
		byte++;
	return (byte >> ((16 - clocks) & 7)) & 1;
}

static bool busy(void) { return mode == STUCK; }
static bool reset_ready(void) { ++resets; return true; }
struct query;
static void report(const struct query *, const uint8_t *, bool, bool, bool);
#include "../app/src/ssd1683_read.h"

static void report(const struct query *q, const uint8_t *p, bool first, bool same, bool blank)
{
	assert(first == (transaction <= 8 && transaction % 2));
	assert(blank == (mode == LOW || mode == HIGH));
	assert(same == !(mode == UNSTABLE && transaction == 11));
	if (mode == GOOD)
		assert(p[q->len - 1] == (q->op == 0x2f ? 1 : 0xa5));
}

int main(void)
{
	const unsigned counts[] = {17, 1, 1, 11, 0, 0};
	for (mode = GOOD; mode <= CONFLICT; ++mode) {
		transaction = resets = 0;
		pins[CS] = true;
		assert(investigate() == (mode == GOOD));
		assert(transaction == counts[mode]);
		assert(resets == (transaction > 8 ? 2 : 1));
		assert(!out && pins[CS] && !pins[SCK]);
	}
}
