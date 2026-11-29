#pragma once

// A sampling profiler for developers (sampler.cpp): threads join it, and report() prints where each kind spent its time.

#include <memory>
#include <string>

namespace mhf::ctr {

class Sampler {
public:
    Sampler();
    ~Sampler();
    Sampler(const Sampler&) = delete;
    Sampler& operator=(const Sampler&) = delete;

    // The calling thread is sampled from now on, counted under `name` (threads with the same name are summed).
    void add_this_thread(const std::string& name);
    // Samples are only counted while this is on (it starts on).
    void set_active(bool on);
    // Stops sampling and prints the `top` busiest functions of each kind of thread.
    void report(int top);

private:
    struct Impl;
    std::unique_ptr<Impl> impl_;
};

// The sampler threads join when MHF_SAMPLE is set, or null.
Sampler* global_sampler();

} // namespace mhf::ctr
