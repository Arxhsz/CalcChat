# Host tests for the firmware's pure C++ parsers.
CXX ?= c++
CXXFLAGS = -std=c++17 -Wall -Wextra -g -fsanitize=address,undefined

test_http_stream: test_http_stream.cpp ../../src/net/http_stream.cpp ../../src/net/http_stream.h
	$(CXX) $(CXXFLAGS) -o $@ test_http_stream.cpp ../../src/net/http_stream.cpp

test: test_http_stream
	./test_http_stream

clean:
	rm -rf test_http_stream test_http_stream.dSYM

.PHONY: test clean
