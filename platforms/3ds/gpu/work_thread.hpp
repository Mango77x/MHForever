#pragma once

#include <chrono>
#include <condition_variable>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <deque>
#include <functional>
#include <memory>
#include <mutex>
#include <new>
#include <optional>
#include <string>
#include <thread>
#include <type_traits>
#include <utility>
#include <vector>

namespace mhf::ctr {

// A thread that runs, in order, the work another thread records for it: the OpenGL backend's calls, so the driver's
// time and the window's swap leave the thread that runs the title (pica_gl.cpp). The recording thread writes small
// function objects, and the data they read, into batches of memory that go to the worker when sent and come back once
// run; nothing is allocated per call. Only one thread records.
class WorkThread {
public:
    // `name` is the thread's, for the sampling profiler.
    explicit WorkThread(std::string name);
    // Runs what was recorded, then stops the thread.
    ~WorkThread();
    WorkThread(const WorkThread&) = delete;
    WorkThread& operator=(const WorkThread&) = delete;

    // Records `f` to run after everything recorded before it. It is copied byte for byte and never destroyed, so it can
    // hold values and pointers only; data it reads goes in copy() or room() first.
    // `when` says in which of a held stretch's passes it runs (hold()).
    enum class When : std::uint8_t { Every, First, Last };
    template <class F>
    void post(const F& f, When when = When::Every) {
        static_assert(std::is_trivially_copyable_v<F> && std::is_trivially_destructible_v<F>, "work holds values and pointers only");
        void* payload = reserve(sizeof(F), 0, [](void* self) { (*static_cast<F*>(self))(); }, when);
        new (payload) F(f);
    }
    // Room for `bytes` that stays until the work recorded right after it has run.
    void* room(std::size_t bytes) { return reserve(bytes, kRecordSlack, nullptr); }
    template <class T>
    const T* copy(const T* data, std::size_t count) {
        if (data == nullptr || count == 0) return nullptr;
        void* at = room(count * sizeof(T));
        std::memcpy(at, data, count * sizeof(T));
        return static_cast<const T*>(at);
    }
    // Sends what was recorded so far; the worker starts on it at once.
    void submit();
    // Sends what was recorded once it is worth the worker's while.
    void submit_some() {
        if (current_ != nullptr && current_->used >= kSubmitAt) submit();
    }
    // Runs `f` on the worker after everything recorded, and returns once it has run. `apart`: what was recorded since the
    // last stretch ended belongs to none.
    void run_now(const std::function<void()>& f, bool apart = false);
    // Runs `f` on the worker at its next opportunity, whatever waits, and returns once it has run.
    void run_aside(const std::function<void()>& f);

    // Work that runs more than once, for the pictures between two (between.hpp). While held, the worker keeps what is sent
    // until the stretch ends (end_stretch) and then runs only `f`, which plays the stretch as often as it likes. When
    // something has to wait for the worker in the middle (run_now), or no batch is left, what there is of the stretch runs at
    // once, the rest follows as it comes, and `f` finds it not whole().
    void hold(bool on) {
        submit();
        holding_ = on;
    }
    [[nodiscard]] bool holding() const { return holding_; }
    template <class F>
    void end_stretch(const F& f) {
        post(f);
        send(Sent::End);
    }
    // Runs what was recorded of the stretch so far, now.
    void run_held() { run_now([] {}); }
    // For `f` on the worker: whether the stretch waits to be played, and a pass over it.
    [[nodiscard]] bool whole() const { return !broken_; }
    void play(bool first, bool last);
    // Called by the worker whenever nothing is under way: does what is due, and says when it wants to be called again. Not while held.
    using Clock = std::chrono::steady_clock;
    void set_idle(std::function<std::optional<Clock::time_point>()> idle);
    // Has it called soon.
    void poke() {
        {
            std::lock_guard lock(mutex_);
            poked_ = true;
        }
        changed_.notify_all();
    }
    // Waits until the worker has run everything recorded.
    void finish() { run_now([] {}); }

    // Batches go out at a quarter of a megabyte, so the worker starts early, and enough of them for a few frames of
    // draws to be on their way: a frame of MH4U's records about four megabytes.
    static constexpr std::size_t kBatchSize = 1u << 20;
    static constexpr std::size_t kSubmitAt = 256u << 10;
    static constexpr std::size_t kBatches = 48;

private:
    // A record: what to run (nothing for data handed out by room()) and how far the next one is.
    struct Record {
        void (*run)(void*);
        std::uint32_t size;
        When when;
    };
    static_assert(sizeof(Record) == 16);
    struct Batch {
        std::unique_ptr<std::byte[]> bytes;
        std::size_t capacity{};
        std::size_t used{};
        bool single{}; // made for one call's data, let go once run
    };
    static constexpr std::size_t kRecordSlack = 512; // the record that follows a room() lands in the same batch
    static constexpr std::size_t round(std::size_t n) { return (n + 15) & ~std::size_t{15}; }

    enum class Sent : std::uint8_t { Plain, Held, Now, Apart, End };

    void* reserve(std::size_t bytes, std::size_t slack, void (*run)(void*), When when = When::Every);
    Batch* take(std::size_t capacity);
    void send(Sent how);
    void run();
    void run_batch(Batch& batch, bool first, bool last, const Record* until = nullptr);
    void run_held_batches();
    void give_back(Batch* batch);

    std::mutex mutex_;
    std::condition_variable changed_;
    std::deque<std::pair<Batch*, Sent>> sent_;
    std::deque<std::pair<const std::function<void()>*, bool*>> aside_;
    std::vector<Batch*> free_;
    std::vector<std::unique_ptr<Batch>> all_;
    std::size_t made_{};
    Batch* current_{};
    bool stopping_{};
    bool starving_{}; // the recorder waits for a batch
    bool poked_{};
    bool holding_{};  // the recorder's
    std::vector<Batch*> held_; // the worker's from here on
    const Record* end_{};      // the record that ends the stretch under way
    bool broken_{};            // part of the stretch has run
    std::function<std::optional<Clock::time_point>()> idle_;
    std::string name_;
    std::thread worker_;
};

} // namespace mhf::ctr
