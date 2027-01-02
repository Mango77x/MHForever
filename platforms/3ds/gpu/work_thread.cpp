#include "work_thread.hpp"

#include "sampler.hpp"

#include <tuple>
#include <utility>

namespace mhf::ctr {

WorkThread::WorkThread(std::string name) : name_(std::move(name)) {
    worker_ = std::thread([this] { run(); });
}

WorkThread::~WorkThread() {
    submit();
    {
        std::lock_guard lock(mutex_);
        stopping_ = true;
    }
    changed_.notify_all();
    worker_.join();
}

WorkThread::Batch* WorkThread::take(std::size_t capacity) {
    std::unique_lock lock(mutex_);
    if (capacity > kBatchSize) { // one call's data alone: a batch of its own, let go once run
        auto batch = std::make_unique<Batch>();
        batch->bytes = std::make_unique<std::byte[]>(capacity);
        batch->capacity = capacity;
        batch->single = true;
        return batch.release();
    }
    if (free_.empty() && made_ < kBatches) {
        ++made_;
        auto batch = std::make_unique<Batch>();
        batch->bytes = std::make_unique<std::byte[]>(kBatchSize);
        batch->capacity = kBatchSize;
        all_.push_back(std::move(batch));
        return all_.back().get();
    }
    starving_ = free_.empty(); // the worker is that far behind, or keeps them all: it has to let go of some
    if (starving_) changed_.notify_all();
    changed_.wait(lock, [this] { return !free_.empty(); });
    starving_ = false;
    Batch* batch = free_.back();
    free_.pop_back();
    return batch;
}

void* WorkThread::reserve(std::size_t bytes, std::size_t slack, void (*run)(void*), When when) {
    const std::size_t size = sizeof(Record) + round(bytes);
    if (current_ == nullptr || current_->used + size + slack > current_->capacity) {
        submit();
        current_ = take(size + slack);
    }
    auto* record = reinterpret_cast<Record*>(current_->bytes.get() + current_->used);
    record->run = run;
    record->size = static_cast<std::uint32_t>(size);
    record->when = when;
    current_->used += size;
    return record + 1;
}

void WorkThread::submit() { send(holding_ ? Sent::Held : Sent::Plain); }

void WorkThread::send(Sent how) {
    if (current_ == nullptr || current_->used == 0) return;
    {
        std::lock_guard lock(mutex_);
        sent_.emplace_back(current_, how);
    }
    current_ = nullptr;
    changed_.notify_all();
}

void WorkThread::run_now(const std::function<void()>& f, bool apart) {
    struct Done {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
    } done;
    const std::function<void()>* work = &f;
    Done* signal = &done;
    post([work, signal] {
        (*work)();
        // Told with the lock held: whoever waits is gone, and the signal with it, as soon as it is let go.
        std::lock_guard lock(signal->mutex);
        signal->done = true;
        signal->cv.notify_one();
    });
    send(!holding_ ? Sent::Plain : apart ? Sent::Apart : Sent::Now);
    std::unique_lock lock(done.mutex);
    done.cv.wait(lock, [&] { return done.done; });
}

void WorkThread::run_aside(const std::function<void()>& f) {
    bool done = false;
    std::unique_lock lock(mutex_);
    aside_.emplace_back(&f, &done);
    changed_.notify_all();
    changed_.wait(lock, [&] { return done; });
}

void WorkThread::set_idle(std::function<std::optional<Clock::time_point>()> idle) {
    run_now([&] { idle_ = std::move(idle); });
}

void WorkThread::run_batch(Batch& batch, bool first, bool last, const Record* until) {
    for (std::size_t at = 0; at < batch.used;) {
        auto* record = reinterpret_cast<Record*>(batch.bytes.get() + at);
        if (record == until) return;
        if (record->run != nullptr && (record->when == When::Every || (record->when == When::First ? first : last))) record->run(record + 1);
        at += record->size;
    }
}

void WorkThread::play(bool first, bool last) {
    for (Batch* batch : held_) run_batch(*batch, first, last, end_);
}

void WorkThread::give_back(Batch* batch) {
    batch->used = 0;
    if (batch->single) {
        delete batch;
        return;
    }
    {
        std::lock_guard lock(mutex_);
        free_.push_back(batch);
    }
    changed_.notify_all();
}

void WorkThread::run_held_batches() {
    for (Batch* batch : std::exchange(held_, {})) {
        run_batch(*batch, true, true);
        give_back(batch);
    }
}

void WorkThread::run() {
    if (Sampler* sampler = global_sampler()) sampler->add_this_thread(name_);
    for (;;) {
        // In the middle of a stretch that could not be held nothing else may touch the context.
        const auto next = idle_ && !broken_ ? idle_() : std::nullopt;
        Batch* batch = nullptr;
        Sent how{};
        {
            std::unique_lock lock(mutex_);
            const auto ready = [this] { return !sent_.empty() || !aside_.empty() || stopping_ || poked_ || (starving_ && !held_.empty()); };
            if (!next) {
                changed_.wait(lock, ready);
            } else if (!changed_.wait_until(lock, *next, ready)) {
                continue;
            }
            const bool poked = std::exchange(poked_, false);
            if (!aside_.empty()) {
                const auto [f, done] = aside_.front();
                aside_.pop_front();
                lock.unlock();
                (*f)();
                lock.lock();
                *done = true;
                lock.unlock();
                changed_.notify_all();
                continue;
            }
            if (!sent_.empty()) {
                std::tie(batch, how) = sent_.front();
                sent_.pop_front();
            } else if (stopping_) {
                break;
            } else if (poked) {
                continue;
            }
        }
        if (batch == nullptr) { // the recorder waits for room
            run_held_batches();
            broken_ = true;
            continue;
        }
        if (how == Sent::Held && !broken_) {
            held_.push_back(batch);
            continue;
        }
        if (how == Sent::End) {
            std::size_t at = 0, last = 0;
            for (; at < batch->used; at += reinterpret_cast<Record*>(batch->bytes.get() + at)->size) last = at;
            auto* const end = reinterpret_cast<Record*>(batch->bytes.get() + last);
            end_ = end;
            if (broken_) run_batch(*batch, true, true, end);
            held_.push_back(batch); // what the end reads is in it
            end->run(end + 1);
            end_ = nullptr;
            broken_ = false;
            for (Batch* b : std::exchange(held_, {})) give_back(b);
            continue;
        }
        run_held_batches();
        run_batch(*batch, true, true);
        if (how == Sent::Now) broken_ = true;
        if (how == Sent::Plain) broken_ = false;
        give_back(batch);
    }
    run_held_batches();
}

} // namespace mhf::ctr
