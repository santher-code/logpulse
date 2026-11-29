CXX = g++
CXXFLAGS = -std=c++17 -Wall -Wextra -pthread -O2
LDFLAGS = -lncurses -lrt

all: logpulse loggen

loggen: src/loggen.cpp
	$(CXX) $(CXXFLAGS) src/loggen.cpp -o loggen

logpulse: src/main.cpp src/parser.cpp src/parser.hpp
	$(CXX) $(CXXFLAGS) src/main.cpp src/parser.cpp -o logpulse $(LDFLAGS)

gen: loggen
	./loggen -o data/access.log -n 1000000

run: logpulse
	./logpulse -m lote data/access.log

clean:
	rm -f logpulse loggen data/*.log data/*.log.* *.csv
