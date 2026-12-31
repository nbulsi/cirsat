BUILD_DIR ?= build
REPEAT ?= 1

.PHONY: all test bench compare

all:
	cmake -S . -B "$(BUILD_DIR)" $(TEST_OPTIONS)
	+cmake --build "$(BUILD_DIR)" -j 3

test: TEST_OPTIONS = -DBUILD_TESTING=ON
test: all
	cd "$(BUILD_DIR)" && ctest --output-on-failure

bench compare:
	./regression/run $@ --state "$(BUILD_DIR)" --repeat "$(REPEAT)" $(if $(JOBS),--jobs "$(JOBS)")
