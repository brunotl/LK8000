/*
 * LK8000 Tactical Flight Computer -  WWW.LK8000.IT
 * Released under GNU/GPL License v.2 or later
 * See CREDITS.TXT file for authors and copyrights
 *
 * File:   AsyncLoader.h
 * Author: Bruno de Lacheisserie
 */

#ifndef MapDraw_Terrain_AsyncLoader_h
#define MapDraw_Terrain_AsyncLoader_h

#include <thread>
#include <atomic>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <map>
#include <vector>
#include <unordered_set>
#include <utility>

template <typename KeyT, typename HashKeyT = std::hash<KeyT>>
class AsyncLoader {
 private:
  // { frame, priority }
  using priority_key_t = std::pair<uint32_t, uint32_t>;
  // Using multimap as a priority queue
  using queue_t = std::multimap<priority_key_t, KeyT>;
  using queue_item_t = typename queue_t::value_type;
  // Set of keys currently being processed
  using progress_set_t = std::unordered_set<KeyT, HashKeyT>;

  queue_t _queue; // Priority queue of tasks to be processed
  progress_set_t _in_progress; // Set of keys currently being processed
  const size_t _capacity; // Maximum number of tasks in the queue
  uint32_t _frame_counter = 0; // Current frame counter

  std::mutex _mutex;
  // Condition variable to notify worker threads of new tasks.
  std::condition_variable _cv;
  // Condition variable to notify when loading is complete.
  std::condition_variable _loading_cv;

  // Number of active tasks currently being processed by worker threads.
  std::atomic<int> _active_tasks = 0;
  // Flag indicating whether the loader is running.
  std::atomic<bool> _running = true;
  // Function to load a data asynchronously.
  std::function<void(const KeyT&)> _load;
  // Vector of worker threads.
  std::vector<std::thread> _workers;

 public:
  AsyncLoader(std::function<void(const KeyT&)>&& load, size_t capacity)
      : _capacity(capacity), _load(std::move(load)) {
    unsigned hw = std::thread::hardware_concurrency();
    unsigned num_threads = (hw > 2) ? (hw - 2) : 1;
    for (unsigned i = 0; i < num_threads; ++i) {
      try {
        _workers.emplace_back(&AsyncLoader::workerThread, this);
      }
      catch (...) {
      }
    }
    if (_workers.empty()) {
      throw std::runtime_error("Failed to create any worker threads");
    }
  }

  ~AsyncLoader() {
    WithLock(_mutex, [&]() {
      _running = false;
    });
    // Notify all worker threads to exit.
    _loading_cv.notify_all();
    _cv.notify_all();
    // Join all worker threads to ensure they have exited.
    for (auto& worker : _workers) {
      worker.join();
    }
  }

  void next_frame() {
    WithLock(_mutex, [&]() {
      // If the queues are empty, we can reset the counter.
      if (_queue.empty()) {
        _frame_counter = 0;
      }
      _frame_counter++;
    });
  }

  void Clear() {
    std::unique_lock<std::mutex> lock(_mutex);
    // Wait until all active tasks are finished before clearing the queue.
    _loading_cv.wait(lock, [this] {
      return _active_tasks == 0;
    });
    if (_running) {
      _queue.clear();
      _in_progress.clear();
    }
    // No need to notify, as we are just clearing.
  }

  void requestData(const KeyT& key, uint32_t priority) {
    WithLock(_mutex, [&]() {
      if (_in_progress.count(key)) {
        // If the key is already being processed by a worker, do nothing.
        // The tile is on its way.
        return;
      }

      // remove if already queued to update priority
      remove(key);

      // Combine frame and tile priority.
      auto combined_priority = std::make_pair(_frame_counter, priority);
      if (_queue.size() >= _capacity) {
        // If the queue is full, check if the new item has higher priority
        // than the lowest priority item in the queue.
        auto last = std::prev(_queue.end());
        if (combined_priority >= last->first) {
          return;  // New item is not important enough, discard it.
        }
        // Remove the lowest priority item to make space.
        _queue.erase(last);
      }
      _queue.emplace(combined_priority, key);
    });
    // Notify one worker thread that a new task is available.
    _cv.notify_one();
  }

 private:
  void remove(const KeyT& key) {
    // Remove all occurrences of the key from the queue.
    std::erase_if(_queue, [&key](const auto& item) {
      return item.second == key;
    });
  }

  void workerThread() {
    while (_running) {
      KeyT key;
      {
        std::unique_lock<std::mutex> lock(_mutex);
        _cv.wait(lock, [this] {
          return !_queue.empty() || !_running;
        });

        if (!_running) {
          break; // Exit the worker thread
        }
        if (_queue.empty()) {
          continue; // Queue is empty, wait for new tasks
        }

        // Atomically get and remove the highest priority task
        auto it = _queue.begin();
        key = it->second;
        _queue.erase(it);

        // Mark the key as being processed
        _in_progress.insert(key);
        _active_tasks++; // Increment the count of active tasks
      }

      try {
        _load(key);
      } catch (...) { }

      WithLock(_mutex, [&]() {
        _in_progress.erase(key);
        if (--_active_tasks == 0) {
          // Notify clear() that all loading is finished.
          _loading_cv.notify_all();
        }
      });
    }
  }
};

#endif  // MapDraw_Terrain_AsyncLoader_h
