# Use the same harness sources against either checkout's application objects.
BENCH_DIR := $(dir $(abspath $(firstword $(MAKEFILE_LIST))))
.DEFAULT_GOAL := benchmarks
include Makefile

BENCH_OUT := $(BINDIR)/benchmarks
BENCH_BINS := $(addprefix $(BENCH_OUT)/,image preview cache micro video sws soak)
BENCH_OBJECTS := $(filter-out $(OBJDIR)/main.o,$(OBJECTS))

.PHONY: benchmarks
benchmarks: $(BENCH_BINS)

$(BENCH_OUT)/%: $(BENCH_DIR)%.c $(BENCH_DIR)Makefile $(BENCH_OBJECTS)
	mkdir -p $(@D)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $(INCLUDES) -Isrc -Itests -MMD -MP -MF $@.d -MT $@ \
		$(LDFLAGS) $< $(BENCH_OBJECTS) $(LIBS) -o $@

-include $(addsuffix .d,$(BENCH_BINS))
