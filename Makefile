CC = cc
CFLAGS = -std=c11 -Wall -Wextra -Wpedantic -O2
PYTHON = python3
SOURCES = CreatAndSchedule.c memory.c input.c integrated.c resources.c experiments.c
HEADERS = hospital.h memory.h resources.h integrated.h
LDLIBS = -pthread

.PHONY: all test test-a1 test-integrated test-experiments test-dashboard test-ubsan test-sanitize compare clean package benchmark dashboard

all: hospital hospital-a2 hospital-final

hospital: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) $(SOURCES) $(LDLIBS) -o $@

hospital-a2: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) -DA2_ONLY $(SOURCES) $(LDLIBS) -o $@

hospital-final: $(SOURCES) $(HEADERS)
	$(CC) $(CFLAGS) -DFINAL_DEFAULT $(SOURCES) $(LDLIBS) -o $@

test: test-a1 test-integrated test-experiments test-dashboard memory-tests
	./memory-tests

test-a1: hospital
	$(PYTHON) tests/test_assignment1.py --binary ./hospital

test-integrated: all
	$(PYTHON) tests/test_integrated.py

test-experiments: all lock-benchmark
	$(PYTHON) tests/test_experiments.py

test-dashboard: all lock-benchmark
	$(PYTHON) tests/test_dashboard.py

memory-tests: tests/test_memory.c memory.c memory.h hospital.h
	$(CC) $(CFLAGS) -Werror -I. tests/test_memory.c memory.c -o $@

hospital-ubsan: $(SOURCES) $(HEADERS)
	$(CC) -std=c11 -Wall -Wextra -Wpedantic -Werror -g -O1 \
		-fsanitize=undefined -fno-sanitize-recover=all $(SOURCES) $(LDLIBS) -o $@

test-ubsan: hospital-ubsan all lock-benchmark
	$(PYTHON) tests/test_assignment1.py --binary ./hospital-ubsan
	$(PYTHON) tests/test_integrated.py --binary ./hospital-ubsan
	$(PYTHON) tests/test_experiments.py --binary ./hospital-ubsan

hospital-sanitized: $(SOURCES) $(HEADERS)
	$(CC) -std=c11 -Wall -Wextra -Wpedantic -Werror -g -O1 \
		-fsanitize=address,undefined -fno-omit-frame-pointer $(SOURCES) $(LDLIBS) -o $@

test-sanitize: hospital-sanitized all
	$(PYTHON) tests/test_assignment1.py --binary ./hospital-sanitized --failfast
	$(PYTHON) tests/test_integrated.py --binary ./hospital-sanitized --failfast

compare: hospital
	$(PYTHON) tools/compare_algorithms.py samples/hospital.txt
	$(PYTHON) tools/compare_algorithms.py samples/urgent_burst.txt
	$(PYTHON) tools/compare_integrated.py samples/a2/fragmentation.txt --binary ./hospital

package:
	$(PYTHON) tools/package_submissions.py

lock-benchmark: tools/lock_benchmark.c
	$(CC) $(CFLAGS) -Werror $< -pthread -o $@

benchmark: lock-benchmark
	$(PYTHON) tools/run_benchmarks.py

dashboard: all lock-benchmark
	$(PYTHON) tools/dashboard_server.py

clean:
	$(RM) hospital hospital-a2 hospital-final hospital-ubsan hospital-sanitized memory-tests lock-benchmark
	$(RM) -r hospital.dSYM hospital-a2.dSYM hospital-final.dSYM hospital-ubsan.dSYM hospital-sanitized.dSYM
