#pragma once
#include <vector>
#include <queue>
#include <thread>
#include <mutex>
#include <condition_variable>
#include <functional>
#include <future>
#include <stdexcept>

class ThreadPool {

private:
    std::vector<std::thread> workers;
    std::queue<std::function<void()>> tasks;
    std::mutex queueMutex;
    std::condition_variable condition;
    bool stop;


public:
    explicit ThreadPool(unsigned numThreads) : stop(false) {
        if (numThreads == 0) numThreads = 1;
        for (unsigned i = 0; i < numThreads; ++i) {
            //lambda func: [captures](args){code}
            workers.emplace_back([this]() {
                while (true) {
                    std::function<void()> task;
                    {
                        std::unique_lock<std::mutex> lock(queueMutex);
                        condition.wait(       lock,      [this]() { return stop || !tasks.empty();}      ); //zaspiva i otkluchva mutex-a, dokato ne stane vyarno: 
                                                                                                //pool-ut spira (stop==true) ili v opashkata ima pone 1 zadacha

                        if (stop && tasks.empty()) return; //pri ~ThreadPool condition.notify_all(); idva tuk, za da prikluchi vs nishka
                        //??? if (stop) return;

                        task = std::move(tasks.front());
                        tasks.pop();
                    }
                    task();
                }
                });
        }
    }

    // Добавя задача в опашката и връща std::future за изчакване
    template<class F>
    std::future<void> enqueue(F&& f) {
        auto taskPtr = std::make_shared<std::packaged_task<void()>>(std::forward<F>(f)); //std::foreward keeps it an rvalue?
        //std::packedged task kogato se izpulni zadachata, nyakakuv sharedState se otbelyazva ready?
        std::future<void> res = taskPtr->get_future();//rezultat ot izpulnenieto
        {
            std::unique_lock<std::mutex> lock(queueMutex);
            if (stop) {
                throw std::runtime_error("enqueue on stopped ThreadPool");
            }
            tasks.emplace([taskPtr]() { (*taskPtr)(); });
        }
        condition.notify_one();
        return res;
    }

    ~ThreadPool() {
        {
            std::unique_lock<std::mutex> lock(queueMutex);
            stop = true;
        }
        condition.notify_all();
        for (std::thread& worker : workers) {
            if (worker.joinable()) {
                worker.join();
            }
        }
    }
};