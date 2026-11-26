#include "Parallel.h"

#include <algorithm>
#include <condition_variable>
#include <mutex>
#include <thread>
#include <vector>

namespace cl {

namespace {

thread_local bool tlInsideBand = false;

class Workers {
public:
    static Workers& get()
    {
        static Workers w;
        return w;
    }
    int size() const { return int(threads_.size()) + 1; }
    // job(part) for part = 0 .. parts-1 (parts <= size()); part 0 runs on the calling thread.
    void run(int parts, const std::function<void(int)>& job)
    {
        std::lock_guard<std::mutex> one(runLock_); // one caller at a time
        if (parts <= 1) {
            job(0);
            return;
        }
        struct Mark { // the caller's own band counts as "inside" too
            Mark() { tlInsideBand = true; }
            ~Mark() { tlInsideBand = false; }
        } mark;
        {
            std::lock_guard<std::mutex> lock(m_);
            job_ = &job;
            parts_ = parts;
            pending_ = parts - 1;
            ++generation_;
        }
        wake_.notify_all();
        job(0);
        std::unique_lock<std::mutex> lock(m_);
        finished_.wait(lock, [&] { return pending_ == 0; });
        job_ = nullptr;
    }

private:
    Workers()
    {
        const int n = int(std::clamp(std::thread::hardware_concurrency(), 1u, 8u));
        for (int i = 1; i < n; ++i)
            threads_.emplace_back([this, i] { loop(i); });
    }
    ~Workers()
    {
        {
            std::lock_guard<std::mutex> lock(m_);
            quit_ = true;
        }
        wake_.notify_all();
        for (std::thread& t : threads_)
            t.join();
    }
    void loop(int part)
    {
        unsigned seen = 0;
        for (;;) {
            const std::function<void(int)>* job = nullptr;
            {
                std::unique_lock<std::mutex> lock(m_);
                wake_.wait(lock, [&] { return quit_ || generation_ != seen; });
                if (quit_)
                    return;
                seen = generation_;
                if (part < parts_)
                    job = job_;
            }
            if (!job)
                continue;
            tlInsideBand = true;
            (*job)(part);
            tlInsideBand = false;
            std::lock_guard<std::mutex> lock(m_);
            if (--pending_ == 0)
                finished_.notify_one();
        }
    }

    std::vector<std::thread> threads_;
    std::mutex m_, runLock_;
    std::condition_variable wake_, finished_;
    const std::function<void(int)>* job_ = nullptr;
    int parts_ = 0, pending_ = 0;
    unsigned generation_ = 0;
    bool quit_ = false;
};

} // namespace

void parallelRange(int count, int minPerBand, const std::function<void(int, int)>& body)
{
    const int parts = tlInsideBand ? 1 : std::clamp(count / std::max(1, minPerBand), 1, Workers::get().size());
    if (parts <= 1) {
        body(0, count);
        return;
    }
    Workers::get().run(parts, [&](int part) { body(count * part / parts, count * (part + 1) / parts); });
}

int parallelThreads()
{
    return Workers::get().size();
}

} // namespace cl
