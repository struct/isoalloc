// cpp_hooks.cpp - Every operator new and delete must reach
// IsoAlloc when the library is preloaded
// Copyright 2023 - chris.rohlf@gmail.com

#include "preload_test.h"
#include <cstdlib>
#include <iostream>
#include <map>
#include <memory>
#include <new>
#include <string>
#include <thread>
#include <vector>

struct Big {
    std::vector<char> v;
    Big() : v(1 << 20, 'x') {}
    ~Big() {
        // Runs from the exit handlers after main returns
        v[0] = 'y';
    }
};

static Big g_big;
static void *volatile g_sink;

thread_local std::string tls_str = "a thread local string long enough to live on the heap";

struct alignas(64) A64 {
    char c[200];
};

struct alignas(16384) APage {
    char c[100];
};

int main() {
    preload_resolve();

    // The program binds operator new to the standard library,
    // interposing must redirect that binding
#ifdef __APPLE__
    Dl_info info;
    void *op = reinterpret_cast<void *>(static_cast<void *(*) (size_t)>(&::operator new));

    if(dladdr(op, &info) == 0 || info.dli_fname == NULL || strstr(info.dli_fname, "isoalloc") == NULL) {
        FAIL("operator new is bound to %s", info.dli_fname ? info.dli_fname : "?");
    }
#endif

    char *p = new char[300];
    size_t sz = expect_owned(p, 300, "new char[300]");

    if(sz != 320) {
        FAIL("new char[300] chunk size is %zu, expected 320", sz);
    }

    delete[] p;

    auto *s = new std::string(500, 'q');
    expect_owned(s, sizeof(std::string), "new std::string");
    delete s;

    auto *n = new(std::nothrow) char[400];
    expect_owned(n, 400, "new(nothrow) char[400]");
    delete[] n;

    auto *a = new A64;
    expect_owned(a, sizeof(A64), "new A64");
    expect_aligned(a, 64, "new A64");
    delete a;

    auto *aa = new A64[8];
    expect_aligned(aa, 64, "new A64[8]");
    delete[] aa;

    auto *an = new(std::nothrow) A64;
    expect_owned(an, sizeof(A64), "new(nothrow) A64");
    expect_aligned(an, 64, "new(nothrow) A64");
    delete an;

    // Above a page the aligned new uses a big zone and the sized
    // aligned delete has to cope with that
    auto *pg = new APage;
    expect_owned(pg, sizeof(APage), "new APage");
    expect_aligned(pg, 16384, "new APage");
    delete pg;

    auto *pga = new APage[2];
    expect_aligned(pga, 16384, "new APage[2]");
    delete[] pga;

    // Containers, threads and thread locals
    std::map<int, std::string> m;

    for(int i = 0; i < 10000; i++) {
        m[i] = std::string(i % 500, 'z');
    }

    // A library built without THREAD_SUPPORT is only meant for
    // single threaded programs, the runner tells us to skip
    const int thread_count = getenv("ISO_PRELOAD_NO_THREADS") != nullptr ? 0 : 8;
    std::vector<std::thread> ts;

    for(int i = 0; i < thread_count; i++) {
        ts.emplace_back([i]() {
            tls_str += std::to_string(i);
            std::vector<std::string> v;

            for(int j = 0; j < 1000; j++) {
                v.emplace_back(j % 300, 'a');
            }
        });
    }

    for(auto &t : ts) {
        t.join();
    }

    auto sp = std::make_shared<std::vector<int>>(100000, 7);

    if((*sp)[99999] != 7) {
        FAIL("shared vector contents wrong");
    }

    // A throwing new must throw, a nothrow new must return NULL.
    // The pointer escapes through a volatile so the compiler can
    // not elide the allocation, which C++14 allows for an unused new
    bool threw = false;
    volatile size_t huge = (size_t) 1 << 62;

    try {
        g_sink = new char[huge];
        delete[] static_cast<char *>(g_sink);
    } catch(const std::bad_alloc &) {
        threw = true;
    }

    if(threw == false) {
        FAIL("new did not throw bad_alloc for an impossible size");
    }

    g_sink = new(std::nothrow) char[huge];

    if(g_sink != nullptr) {
        FAIL("nothrow new returned memory for an impossible size");
    }

    std::cout << "cpp_hooks ok " << m.size() << std::endl;
    return 0;
}
