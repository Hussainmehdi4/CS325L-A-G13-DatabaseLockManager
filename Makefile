# G13 shared build wrapper
BUILD ?= build
.PHONY: all run test clean experiments xv6
all:
	cmake -S . -B $(BUILD)
	cmake --build $(BUILD) -j
run: all
	./$(BUILD)/dblm_gui
test: all
	ctest --test-dir $(BUILD) --output-on-failure
clean:
	cmake -E rm -rf $(BUILD)
experiments:
	@echo "Experiments are scheduled for Phase 7."
	@exit 1
xv6:
	@echo "xv6 is scheduled for Phase 6."
	@exit 1
