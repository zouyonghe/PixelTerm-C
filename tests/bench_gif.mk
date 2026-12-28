# make -f tests/bench_gif.mk EXTRA_CFLAGS=-Werror bin/bench_gif
# bin/bench_gif >/dev/null
include Makefile

$(OBJDIR)/bench_gif.o: tests/bench_gif.c $(BUILD_FLAGS_FILE) | $(OBJDIR)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $(INCLUDES) -Itests $(DEPFLAGS) -c $< -o $@

$(BINDIR)/bench_gif: $(OBJDIR)/bench_gif.o $(OBJDIR)/gif_decoder.o $(OBJDIR)/media_buffer.o $(TEST_COMMON_LINK_OBJECTS) $(TEST_RENDER_LINK_OBJECTS) $(BUILD_FLAGS_FILE) | $(BINDIR)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $(INCLUDES) $(LDFLAGS) -o $@ $(filter %.o,$^) $(LIBS)

-include $(OBJDIR)/bench_gif.d
