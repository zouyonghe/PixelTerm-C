# make -f Makefile -f tests/bench_book.mk EXTRA_CFLAGS=-Werror bench-book
.PHONY: bench-book
bench-book: $(filter-out $(OBJDIR)/main.o,$(OBJECTS)) | $(BINDIR)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $(INCLUDES) $(LDFLAGS) -o $(BINDIR)/bench-book tests/bench_book.c $^ $(LIBS)
	$(BINDIR)/bench-book > /dev/null
