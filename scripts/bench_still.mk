.PHONY: bench-still
bench-still: $(filter-out $(OBJDIR)/main.o,$(OBJECTS)) | $(BINDIR)
	$(CC) $(CFLAGS) $(EXTRA_CFLAGS) $(INCLUDES) $(LDFLAGS) -o $(BINDIR)/bench-still scripts/bench_still.c $^ $(LIBS)
	$(BINDIR)/bench-still >/dev/null
