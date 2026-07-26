

#include <array>
#include <chrono>
#include <cstddef>
#include <cstdio>
#include <iostream>
#include <memory>
#include <random>
#include <ratio>
#include <sys/mman.h>

#if defined(__APPLE__)
#include <pthread.h>
#elif defined(__linux__)
#include <pthread.h>
#include <sched.h>
#endif

#if defined(__aarch64__) || defined(__arm64__)
constexpr size_t kCacheLine = 128;
#else
constexpr size_t kCacheLine = 64;
#endif

struct array_entry {
  alignas(kCacheLine) int64_t num;
};
static_assert(sizeof(array_entry) == kCacheLine);

using duration = std::chrono::duration<float>;

duration pointer_chase(array_entry* buf, int n, int k) {
  int spacing = n / k;

  auto pointer_locations = std::make_unique<size_t[]>(k);

  for (int i = 0; i < k; ++i) {
    pointer_locations[i] = i * spacing;
  }

  auto now = std::chrono::steady_clock::now();
  for (int i = 0; i < n; ++i) {
    for (int j = 0; j < k; ++j) {
      *(volatile size_t*)(&pointer_locations[j]) = buf[pointer_locations[j]].num;
    }
  }
  auto diff = std::chrono::steady_clock::now() - now;
  return diff;
}


void initialize_array(array_entry* buf, size_t nelems) {
  for (size_t i = 0; i < nelems; ++i) {
    buf[i].num = i;
  }

  std::random_device rd;
  std::mt19937 gen(rd());
  for (size_t i = 1; i < nelems; ++i) {
    std::uniform_int_distribution<size_t> distrib(0, i - 1);
    std::swap(buf[i], buf[distrib(gen)]);
  }
}

void pin_to_fast_core() {
#if defined(__APPLE__)
  pthread_set_qos_class_self_np(QOS_CLASS_USER_INTERACTIVE, 0);
#elif defined(__linux__)
  cpu_set_t set;
  CPU_ZERO(&set);
  CPU_SET(0, &set);
  pthread_setaffinity_np(pthread_self(), sizeof(set), &set);
#endif
}

#define NTRIALS 10

int main() {
  pin_to_fast_core();

  size_t sz = 1 << 30;
  size_t nelems = sz / sizeof(array_entry);
  sz = nelems*sizeof(array_entry);

  array_entry* buf = (array_entry*)mmap(NULL, sz, PROT_READ | PROT_WRITE, MAP_ANONYMOUS | MAP_PRIVATE, -1, 0);
  if (buf == MAP_FAILED) {
    fprintf(stderr, "map failed\n");
    exit(1);
  }
  initialize_array(buf, nelems);

  std::array<duration, NTRIALS> results;
  std::cout << "k,time_in_seconds,bandwidth_gb_per_s\n";
  for (int k = 1; k < 50; ++k) {
    for (int i = 0; i < NTRIALS; ++i) {
      results[i] = pointer_chase(buf, nelems, k);
    }
    std::sort(results.begin(), results.end());
    double seconds = results[results.size() / 2].count();
    double bytes = (double)nelems * k * sizeof(array_entry);

    std::cout << k << ',' << seconds << ',' << bytes / seconds / 1e9 << std::endl;
  }

  munmap(buf, sz);
  return 0;
}