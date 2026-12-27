# make -f tests/bench_gif.mk EXTRA_CFLAGS=-Werror bin/bench_gif
# bin/bench_gif >/dev/null
include Makefile

$(BINDIR)/bench_gif: tests/bench_gif.c src/gif_player.c include/gif_player.h $(OBJDIR)/media_buffer.o $(TEST_COMMON_LINK_OBJECTS) $(TEST_RENDER_LINK_OBJECTS) | $(BINDIR)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $(INCLUDES) -Itests $(LDFLAGS) -o $@ $< $(filter %.o,$^) $(LIBS)
