#include "alx/thread_pool.h"

#include <algorithm>

namespace alx {

ThreadPool::ThreadPool(unsigned threads) {
	if (threads == 0) {
		unsigned hw = std::thread::hardware_concurrency();
		threads = hw > 1 ? hw - 1 : 0;
	}
	threads = std::min(threads, 32u);
	for (unsigned i = 0; i < threads; i++) {
		workers_.emplace_back([this] { worker_loop(); });
	}
}

ThreadPool::~ThreadPool() {
	{
		std::lock_guard<std::mutex> lock(mutex_);
		quit_ = true;
	}
	wake_.notify_all();
	for (auto &t : workers_) t.join();
}

void ThreadPool::run_items() {
	for (;;) {
		int i = next_.fetch_add(1, std::memory_order_relaxed);
		if (i >= count_) break;
		(*job_)(i);
		remaining_.fetch_sub(1, std::memory_order_acq_rel);
	}
}

void ThreadPool::parallel_for(int count, const std::function<void(int)> &fn) {
	if (count <= 0) return;
	if (workers_.empty() || count == 1) {
		for (int i = 0; i < count; i++) fn(i);
		return;
	}
	{
		std::lock_guard<std::mutex> lock(mutex_);
		job_ = &fn;
		count_ = count;
		next_.store(0);
		remaining_.store(count);
		generation_++;
	}
	wake_.notify_all();
	run_items();
	std::unique_lock<std::mutex> lock(mutex_);
	// Wait until all items ran and no worker still holds a reference to fn.
	done_.wait(lock, [this] { return remaining_.load() == 0 && busy_workers_ == 0; });
	job_ = nullptr;
}

void ThreadPool::worker_loop() {
	unsigned seen = 0;
	std::unique_lock<std::mutex> lock(mutex_);
	for (;;) {
		wake_.wait(lock, [&] { return quit_ || (generation_ != seen && job_ != nullptr); });
		if (quit_) return;
		seen = generation_;
		busy_workers_++;
		lock.unlock();
		run_items();
		lock.lock();
		busy_workers_--;
		if (busy_workers_ == 0 && remaining_.load() == 0) done_.notify_all();
	}
}

} // namespace alx
