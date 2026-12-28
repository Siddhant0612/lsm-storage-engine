CXX ?= c++
CPPFLAGS += -Iinclude -fPIC
CXXFLAGS ?= -std=c++17 -O2 -Wall -Wextra -Wpedantic
LDLIBS += -pthread
CORE := skip_list record_io wal sstable manifest db
OBJECTS := $(addprefix build/,$(addsuffix .o,$(CORE)))
TEST_OBJECTS := $(addprefix build/test/,$(addsuffix .o,$(CORE)))
.PHONY: all test bench clean
all: build/lsmdb build/lsm_tests build/lsm_bench build/lsm_migrate build/liblsm_bridge.so

build/%.o: src/%.cpp
	@mkdir -p build
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -MMD -MP -c $< -o $@

build/test/%.o: src/%.cpp
	@mkdir -p build/test
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -DLSM_TEST_FAULTS -MMD -MP -c $< -o $@

build/lsmdb: src/main.cpp $(OBJECTS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@ $(LDLIBS)

build/lsm_migrate: src/migrate.cpp $(OBJECTS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@ $(LDLIBS)

build/lsm_bench: benchmarks/benchmark.cpp $(OBJECTS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $^ -o $@ $(LDLIBS)

build/lsm_tests: tests/test_engine.cpp tests/advanced.inc $(TEST_OBJECTS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) -DLSM_TEST_FAULTS $< $(TEST_OBJECTS) -o $@ $(LDLIBS)

test: build/lsm_tests
	./build/lsm_tests

bench: build/lsm_bench
	./build/lsm_bench 1000

clean:
	rm -rf build

-include $(OBJECTS:.o=.d) $(TEST_OBJECTS:.o=.d)

SHARED := $(if $(filter Darwin,$(shell uname -s)),-dynamiclib,-shared)
build/liblsm_bridge.so: src/bridge.cpp $(OBJECTS)
	$(CXX) $(CPPFLAGS) $(CXXFLAGS) $(SHARED) $^ -o $@ $(LDLIBS)

.PHONY: integration
integration: all
	bash tests/smoke.sh
	python3 tests/network_test.py
