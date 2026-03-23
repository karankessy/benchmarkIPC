all:
	$(MAKE) -C shared_memory
	$(MAKE) -C message_passing
	$(MAKE) -C benchmark

clean:
	$(MAKE) -C shared_memory clean
	$(MAKE) -C message_passing clean
	$(MAKE) -C benchmark clean

.PHONY: all clean
