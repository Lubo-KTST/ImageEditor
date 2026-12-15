#pragma once
#include <vector>
#include <queue>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <future>
#include <stdexcept>

class ThreadPool
{
private:
    std::vector<std::thread> workers;
    std::queue<std::function<void()>> tasks;
    std::mutex queueMutex;
    std::condition_variable condition;
    bool stop;

public:
    explicit ThreadPool(unsigned numThreads) : stop(false)
    {
        if (numThreads == 0) numThreads = 1;

        for (unsigned i = 0; i < numThreads; ++i)
        {
            workers.emplace_back([this]()
                {
                    while (true)
                    {
                        std::function<void()> task;
                        {
                            std::unique_lock<std::mutex> lock(queueMutex);
                            //заспива и отключва mutex-а, докато пулът не спре или не дойде задача
                            condition.wait(lock, [this]()
                                {
                                    return stop || !tasks.empty();
                                });

                            //при деструктора (stop == true) довършва останалите задачи и излиза
                            if (stop && tasks.empty()) return;

                            task = std::move(tasks.front());
                            tasks.pop();
                        }
                        task();
                    }
                });
        }
    }

    //добавя задача в опашката и връща std::future за изчакване
    template<class F>
    std::future<void> enqueue(F&& f)
    {
        //std::forward запазва rvalue типа, а packaged_task свързва функцията със shared state за future
        auto taskPtr = std::make_shared<std::packaged_task<void()>>(std::forward<F>(f));
        std::future<void> res = taskPtr->get_future();

        {
            std::unique_lock<std::mutex> lock(queueMutex);
            if (stop)
            {
                throw std::runtime_error("enqueue on stopped ThreadPool");
            }
            tasks.emplace([taskPtr]()
                {
                    (*taskPtr)();
                });
        }

        condition.notify_one();
        return res;
    }

    ~ThreadPool()
    {
        {
            std::unique_lock<std::mutex> lock(queueMutex);
            stop = true;
        }
        condition.notify_all();

        for (std::thread& worker : workers)
        {
            if (worker.joinable())
            {
                worker.join();
            }
        }
    }
};