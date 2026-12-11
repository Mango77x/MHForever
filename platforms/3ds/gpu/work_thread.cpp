#include "work_thread.hpp"

#include "sampler.hpp"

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
    changed_.wait(lock, [this] { return !free_.empty(); }); // the worker is that far behind: wait for it
    Batch* batch = free_.back();
    free_.pop_back();
    return batch;
}

void* WorkThread::reserve(std::size_t bytes, std::size_t slack, void (*run)(void*)) {
    const std::size_t size = sizeof(Record) + round(bytes);
    if (current_ == nullptr || current_->used + size + slack > current_->capacity) {
        submit();
        current_ = take(size + slack);
    }
    auto* record = reinterpret_cast<Record*>(current_->bytes.get() + current_->used);
    record->run = run;
    record->size = size;
    current_->used += size;
    return record + 1;
}

void WorkThread::submit() {
    if (current_ == nullptr || current_->used == 0) return;
    {
        std::lock_guard lock(mutex_);
        sent_.push_back(current_);
    }
    current_ = nullptr;
    changed_.notify_all();
}

void WorkThread::run_now(const std::function<void()>& f) {
    struct Done {
        std::mutex mutex;
        std::condition_variable cv;
        bool done = false;
    } done;
    const std::function<void()>* work = &f;
    Done* signal = &done;
    post([work, signal] {
        (*work)();
        {
            std::lock_guard lock(signal->mutex);
            signal->done = true;
        }
        signal->cv.notify_one();
    });
    submit();
    std::unique_lock lock(done.mutex);
    done.cv.wait(lock, [&] { return done.done; });
}

void WorkThread::run() {
    if (Sampler* sampler = global_sampler()) sampler->add_this_thread(name_);
    for (;;) {
        Batch* batch = nullptr;
        {
            std::unique_lock lock(mutex_);
            changed_.wait(lock, [this] { return !sent_.empty() || stopping_; });
            if (sent_.empty()) return;
            batch = sent_.front();
            sent_.pop_front();
        }
        for (std::size_t at = 0; at < batch->used;) {
            auto* record = reinterpret_cast<Record*>(batch->bytes.get() + at);
            if (record->run != nullptr) record->run(record + 1);
            at += record->size;
        }
        batch->used = 0;
        if (batch->single) {
            delete batch;
            continue;
        }
        {
            std::lock_guard lock(mutex_);
            free_.push_back(batch);
        }
        changed_.notify_all();
    }
}

} // namespace mhf::ctr
