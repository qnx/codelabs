QCC ?= qcc
QNX_ARCH ?= gcc_ntox86_64
CFLAGS := -V$(QNX_ARCH) -std=c11 -O2 -Wall -Wextra -Werror

CC_HOST ?= gcc
BUILD := build

.PHONY: all clean check-proto

all: $(BUILD)/lab-arbiter $(BUILD)/lab-lane $(BUILD)/lab-seu

$(BUILD):
	@mkdir -p $(BUILD)

$(BUILD)/lab-arbiter: lab_arbiter.c lab_proto.h | $(BUILD)
	$(QCC) $(CFLAGS) lab_arbiter.c -o $@ -lm

$(BUILD)/lab-lane: lab_lane.c lab_proto.h | $(BUILD)
	$(QCC) $(CFLAGS) lab_lane.c -o $@ -lm

$(BUILD)/lab-seu: lab_seu.c lab_proto.h | $(BUILD)
	$(QCC) $(CFLAGS) lab_seu.c -o $@ -lm

check-proto: lab_proto.h
	printf '#include "lab_proto.h"\nint main(void){lab_lane_state_t s;volatile uint64_t g=1;lab_state_init(&s,&g);uint32_t c=0;int32_t r=lab_compute_step(&s,&c);return (r==-10000&&c!=0)?0:1;}\n' | $(CC_HOST) -std=c11 -O2 -Wall -Wextra -Werror -I. -x c - -o /tmp/check_lab_proto -lm
	/tmp/check_lab_proto
	rm -f /tmp/check_lab_proto

clean:
	rm -rf $(BUILD)
