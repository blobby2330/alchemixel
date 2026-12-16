// Minimal fork-join thread pool: parallel_for blocks until every index ran.
#pragma once

#include <atomic>
#include <condition_variable>
#include <functional>
#include <mutex>
#include <thread>
#include <vector>

namespace alx {

class ThreadPool {
public:
	// threads = 0 picks hardware_concurrency - 1 (the caller also works).
	explicit ThreadPool(unsigned threads = 0);
	~ThreadPool();
	ThreadPool(const ThreadPool &) = delete;
	ThreadPool &operator=(const ThreadPool &) = delete;

	// Runs fn(i) for i in [0, count). The calling thread takes part.
	void parallel_for(int count, const std::function<void(int)> &fn);

	unsigned worker_count() const { return unsigned(workers_.size()); }

private:
	void worker_loop();
	void run_items();

	std::vector<std::thread> workers_;
	std::mutex mutex_;
	std::condition_variable wake_;
	std::condition_variable done_;
	const std::function<void(int)> *job_ = nullptr;
	int count_ = 0;
	std::atomic<int> next_{ 0 };
	std::atomic<int> remaining_{ 0 };
	unsigned generation_ = 0;
	int busy_workers_ = 0;
	bool quit_ = false;
};

} // namespace alx
