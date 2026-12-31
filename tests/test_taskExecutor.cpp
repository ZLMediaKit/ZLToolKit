#include <atomic>
#include <chrono>
#include <iostream>
#include <stdexcept>
#include <thread>
#include <vector>
#include "Poller/EventPoller.h"
#include "Poller/PollerSelection.h"
#include "Thread/TaskExecutor.h"
#include "Util/logger.h"

using namespace toolkit;

namespace {
class TestExecutor : public TaskExecutor {
public:
	// Keep only the current sleep/run interval so the load is either 0 or 100.
	TestExecutor() : TaskExecutor(0) {}

	Task::Ptr async(TaskIn task, bool) override {
		task();
		return nullptr;
	}
};

class TestPool : public TaskExecutorGetterImp {
public:
	TestPool() {
		for (int i = 0; i < 4; ++i) {
			_threads.emplace_back(std::make_shared<TestExecutor>());
		}
	}

	using TaskExecutorGetterImp::_threads;
};

bool waitForLoad(TaskExecutorGetterImp &pool, const std::vector<int> &expected) {
	const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(2);
	while (pool.getExecutorLoad() != expected) {
		if (std::chrono::steady_clock::now() >= deadline) {
			std::cerr << "Executor load did not stabilize\n";
			return false;
		}
		std::this_thread::yield();
	}
	return true;
}

bool testAsyncRotation() {
	TestPool pool;
	// Inline execution makes the first submission win deterministically.
	for (int i = 0; i < 8; ++i) {
		TaskExecutor::Ptr first;
		pool.getExecutor([&](const TaskExecutor::Ptr &executor) { first = executor; });
		if (first != pool._threads[i % 4]) {
			std::cerr << "Async submission did not rotate at call " << i << '\n';
			return false;
		}
	}
	std::cout << "[PASS] Async first submission rotated across " << pool.getExecutorSize() << " executors\n";
	return true;
}

bool testCpuTolerance() {
	toolkit::detail::PollerSelection selection;
	selection.add({ 0, 104, 4, 10 });
	selection.add({ 1, 102, 2, 13 });
	selection.add({ 2, 100, 0, 16 });
	const auto strict = selection.best(0);
	const auto close = selection.best(3);
	if (!strict || strict->index != 0 || !close || close->index != 1 || close->pending != 2) {
		std::cerr << "CPU tolerance must be inclusive and anchored to the lowest load\n";
		return false;
	}
	selection.clear();
	selection.add({ 2, 100, 0, 16 });
	selection.add({ 1, 102, 2, 13 });
	selection.add({ 0, 104, 4, 10 });
	const auto reversed = selection.best(3);
	if (!reversed || reversed->index != 1) {
		std::cerr << "Changing the start position changed the CPU tolerance band\n";
		return false;
	}

	// Fixed CPU samples during a burst, with all four pollers inside the fd threshold.
	std::size_t pending[4] {};
	for (std::size_t n = 0; n < 100; ++n) {
		selection.clear();
		for (std::size_t i = 0; i < 4; ++i) {
			const auto index = (n + i) % 4;
			selection.add({ index, 1000 + pending[index], pending[index], 10 + static_cast<int>(index) });
		}
		const auto winner = selection.best(3);
		if (!winner || winner->index != n % 4) {
			std::cerr << "Unexpected pick during burst at request " << n << '\n';
			return false;
		}
		++pending[winner->index];
	}
	std::cout << "[PASS] CPU tolerance, simulated burst per poller: "
			  << pending[0] << ", " << pending[1] << ", " << pending[2] << ", " << pending[3] << '\n';
	return true;
}

bool testFdTieBreak() {
	EventPollerPool::setPoolSize(2);
	auto &pool = EventPollerPool::Instance();
	for (int invalid : { -1, 101 }) {
		try {
			pool.setCpuLoadTolerance(invalid);
			std::cerr << "Accepted invalid CPU tolerance: " << invalid << '\n';
			return false;
		} catch (const std::invalid_argument &) {
			// Expected for values outside [0, 100].
		}
	}
	pool.for_each([](const TaskExecutor::Ptr &executor) { executor->sync([]() {}); });
	if (!waitForLoad(pool, { 0, 0 })) {
		return false;
	}
	auto first = pool.getFirstPoller();
	auto held = first->reserveFd();
	std::shared_ptr<void> reservation;
	auto second = pool.getPollerAndReserveFd(reservation);
	if (second == first || second->pendingFdCount() != 1 || first->pendingFdCount() != 1) {
		std::cerr << "Equal CPU load did not favor fewer pending fds\n";
		return false;
	}
	pool.setCpuLoadTolerance(0);
	if (pool.getPoller(false) != second || pool.getPoller(false) != first) {
		std::cerr << "Full ties did not rotate\n";
		return false;
	}
	held.reset();
	pool.setCpuLoadTolerance(100);
	if (pool.getPoller(false) != first) {
		std::cerr << "Released fd reservation was not reflected in selection\n";
		return false;
	}
	pool.setCpuLoadTolerance(3);
	std::cout << "[PASS] FD reservation, tie rotation and release on " << pool.getExecutorSize() << " pollers\n";
	return true;
}
} // namespace

int main() {
	Logger::Instance().add(std::make_shared<ConsoleChannel>("test", LWarn));
	Logger::Instance().setWriter(std::make_shared<AsyncLogWriter>());
	const bool async_ok = testAsyncRotation();
	if (!testCpuTolerance() || !testFdTieBreak() || !async_ok) {
		return 1;
	}
	TestPool pool;
	auto &threads = pool._threads;
	for (int i = 0; i < 8; ++i) {
		if (pool.getExecutor() != threads[i % 4]) {
			std::cerr << "Idle executors did not rotate\n";
			return 1;
		}
	}

	threads[0]->sleepWakeUp();
	threads[3]->sleepWakeUp();
	if (!waitForLoad(pool, { 100, 0, 0, 100 })) {
		return 1;
	}
	for (int i = 0; i < 8; ++i) {
		if (pool.getExecutor() != threads[1 + i % 2]) {
			std::cerr << "Tied minimum-load executors did not rotate\n";
			return 1;
		}
	}
	std::cout << "[PASS] Sync rotation with all idle and partially idle executors\n";

	threads[1]->sleepWakeUp();
	threads[2]->sleepWakeUp();
	if (!waitForLoad(pool, { 100, 100, 100, 100 })) {
		return 1;
	}
	std::atomic<int> counts[4] {};
	std::atomic<int> callbacks { 0 };
	std::vector<std::thread> callers;
	for (int i = 0; i < 8; ++i) {
		callers.emplace_back([&]() {
			for (int n = 0; n < 1000; ++n) {
				auto selected = pool.getExecutor();
				for (int j = 0; j < 4; ++j) {
					if (selected == threads[j]) {
						++counts[j];
					}
				}
				pool.getExecutor([&](const TaskExecutor::Ptr &) { ++callbacks; });
			}
		});
	}
	for (auto &caller : callers) {
		caller.join();
	}
	for (auto &count : counts) {
		if (count != 2000) {
			std::cerr << "Unbalanced busy executors: " << count << '\n';
			return 1;
		}
	}
	if (callbacks != 8000) {
		std::cerr << "Unexpected callback count: " << callbacks << '\n';
		return 1;
	}
	std::cout << "[PASS] " << callers.size() << " concurrent callers, sync picks per executor: "
			  << counts[0] << ", " << counts[1] << ", " << counts[2] << ", " << counts[3]
			  << "; async callbacks: " << callbacks << '\n';
	std::cout << "[PASS] All test_taskExecutor checks passed\n";
	return 0;
}