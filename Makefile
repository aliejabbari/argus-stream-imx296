CXX      ?= g++
CXXFLAGS ?= -O2 -std=c++17 $(shell pkg-config --cflags opencv4)
LDLIBS   ?= $(shell pkg-config --libs opencv4)

imx296_view: imx296_view.cpp
	$(CXX) $(CXXFLAGS) $< -o $@ $(LDLIBS)

clean:
	rm -f imx296_view
