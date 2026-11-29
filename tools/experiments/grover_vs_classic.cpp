// God's Hand of Principality and Demise. Copyright (c) 2026 deatuamae67-crypto.
// All rights reserved; see LICENSE. Forking is not allowed: contribute through issues.
//
// The quantum experiment of issue #36 ("experiment with quantum logic, algorithms and computing;
// implement it if it is faster, else not"). Not part of the game: build and run it with
//   g++ -O2 -o grover tools/experiments/grover_vs_classic.cpp && ./grover
//
// What it measured (x86-64, one core):
//      notes    binary (ns)    cursor (ns)  Grover sim (ns)    iters   P(found)
//         256           13.4            0.9             7121       12     0.9999
//        1024           32.4            1.3            56164       25     0.9995
//        4096           53.4            5.5           431133       50     0.9999
//       16384           69.1           16.1          4704676      100     1.0000
//       65536           96.5           23.1         37729768      201     1.0000
//      262144          120.4           61.0        338160474      402     1.0000
//
// Grover's search needs about sqrt(N) oracle calls even on a real quantum computer (402 for
// 262,144 notes) where a binary search over sorted note times needs log2(N) (18), and the
// engine's cursor - songs play forward - about one. On the CPUs and GPUs players have, a
// quantum algorithm runs as a simulation of its state (N amplitudes touched every step):
// 500 to 2,800,000 times slower here. So none of it is in the game.

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <random>
#include <vector>
using Clock = std::chrono::steady_clock;
static double secs(Clock::time_point a) { return std::chrono::duration<double>(Clock::now() - a).count(); }

// Grover over N = 2^q items, marking the index whose note time is the first >= t.
static size_t grover(const std::vector<double>& times, double t, int q, int& iterations, double& pSuccess) {
    const size_t N = size_t(1) << q;
    std::vector<double> amp(N, 1.0 / std::sqrt(double(N)));  // real amplitudes suffice for Grover
    auto oracle = [&](size_t i) { return i < times.size() && times[i] >= t && (i == 0 || times[i - 1] < t); };
    iterations = int(std::floor(3.14159265358979323846 / 4 * std::sqrt(double(N))));
    for (int k = 0; k < iterations; ++k) {
        for (size_t i = 0; i < N; ++i)
            if (oracle(i)) amp[i] = -amp[i];  // phase flip of the marked state
        double mean = 0;
        for (double a : amp) mean += a;
        mean /= double(N);
        for (double& a : amp) a = 2 * mean - a;  // inversion about the mean (the diffusion operator)
    }
    size_t best = 0;
    for (size_t i = 1; i < N; ++i)
        if (amp[i] * amp[i] > amp[best] * amp[best]) best = i;
    pSuccess = amp[best] * amp[best];
    return best;
}

int main() {
    std::mt19937_64 rng(36);
    std::printf("%10s %14s %14s %16s %8s %10s\n", "notes", "binary (ns)", "cursor (ns)", "Grover sim (ns)", "iters", "P(found)");
    for (int q : {8, 10, 12, 14, 16, 18}) {
        const size_t N = size_t(1) << q;
        std::vector<double> times(N);
        double at = 0;
        for (double& x : times) x = (at += 1 + double(rng() % 50));
        std::vector<double> queries(4096);
        for (double& x : queries) x = double(rng() % uint64_t(at));
        std::sort(queries.begin(), queries.end());  // songs play forward: the cursor's case
        // binary search
        auto t0 = Clock::now();
        size_t sink = 0;
        for (int rep = 0; rep < 200; ++rep)
            for (double x : queries) sink += size_t(std::lower_bound(times.begin(), times.end(), x) - times.begin());
        const double bin = secs(t0) / (200.0 * queries.size()) * 1e9;
        // the engine's cursor: moves forward with the song
        t0 = Clock::now();
        for (int rep = 0; rep < 200; ++rep) {
            size_t c = 0;
            for (double x : queries) {
                while (c < N && times[c] < x) ++c;
                sink += c;
            }
        }
        const double cur = secs(t0) / (200.0 * queries.size()) * 1e9;
        // Grover, simulated (a few queries: it is slow)
        int iters = 0;
        double p = 0;
        const int gq = q <= 12 ? 64 : q <= 14 ? 8 : 2;
        t0 = Clock::now();
        bool right = true;
        for (int i = 0; i < gq; ++i) {
            const double x = queries[size_t(i) * 37 % queries.size()];
            const size_t g = grover(times, x, q, iters, p);
            right = right && g == size_t(std::lower_bound(times.begin(), times.end(), x) - times.begin());
        }
        const double gro = secs(t0) / gq * 1e9;
        std::printf("%10zu %14.1f %14.1f %16.0f %8d %10.4f%s\n", N, bin, cur, gro, iters, p, right ? "" : " (wrong answers)");
        if (sink == 42) std::puts("");
    }
}
