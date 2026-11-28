.PHONY: build test asan run demo clean format

build:
	./scripts/build.sh

test: build
	ctest --test-dir build --output-on-failure

asan:
	cmake --preset asan
	cmake --build build-asan
	ctest --test-dir build-asan --output-on-failure

run: build
	./scripts/run.sh

demo: build
	./scripts/demo.sh

clean:
	rm -rf build build-debug build-asan
