// ImageTests.cpp : This file contains the 'main' function. Program execution begins and ends there.
//

#include <iostream>
#include <vector>
#include <atomic>
#include <cassert>

#include "Protocol.h"
#include "ThreadPool.h"
#include "ImageFilters.h"

//Тест 1: валидация на RequestHeader (защита от невалидни данни)
void testProtocolValidation()
{
    NetProtocol::RequestHeader validReq{};
    validReq.magic = NetProtocol::magicNumber;
    validReq.filterType = NetProtocol::FILTER_GAUSS;
    validReq.threadCount = 4;
    validReq.width = 100;
    validReq.height = 100;
    validReq.payloadSize = 100 * 100 * NetProtocol::RGB_CHANNELS;

    assert(NetProtocol::isValidRequest(validReq) == true);

    //грешен magic number
    NetProtocol::RequestHeader badMagic = validReq;
    badMagic.magic = 0x12345678;
    assert(NetProtocol::isValidRequest(badMagic) == false);

    //несъответстващ payloadSize (защита от Buffer Overflow)
    NetProtocol::RequestHeader badPayload = validReq;
    badPayload.payloadSize = 50;
    assert(NetProtocol::isValidRequest(badPayload) == false);

    //невалиден брой нишки
    NetProtocol::RequestHeader badThreads = validReq;
    badThreads.threadCount = 0;
    assert(NetProtocol::isValidRequest(badThreads) == false);

    std::cout << "[PASS] testProtocolValidation\n";
}

//Тест 2: проверка дали ThreadPool изпълнява всички подадени задачи
void testThreadPoolExecution()
{
    ThreadPool pool(4);
    std::atomic<int> counter(0);
    std::vector<std::future<void>> futures;

    for (int i = 0; i < 20; ++i)
    {
        futures.push_back(pool.enqueue(  [&counter](){counter.fetch_add(1);}  ));
    }

    for (auto& f : futures) f.get();

    assert(counter.load() == 20);
    std::cout << "[PASS] testThreadPoolExecution\n";
}

//Тест 3: проверка на FILTER_INVERT и че 1 нишка и 4 нишки дават еднакъв резултат
void testImageFilterCorrectnessAndParallelism()
{
    const uint32_t width = 4;
    const uint32_t height = 4;
    std::vector<uint8_t> input(width * height * NetProtocol::RGB_CHANNELS, 0);

    //задаваме първия пиксел на (10, 20, 30), а останалите са черни (0, 0, 0)
    input[0] = 10;
    input[1] = 20;
    input[2] = 30;

    ThreadPool pool(4);
    std::vector<uint8_t> outSingleThread;
    std::vector<uint8_t> outMultiThread;

    ImageFilters::processImage(NetProtocol::FILTER_INVERT, 1, input, outSingleThread, width, height, pool);
    ImageFilters::processImage(NetProtocol::FILTER_INVERT, 4, input, outMultiThread, width, height, pool);

    //проверяваме очакваните стойности след негатив (255 - C)
    assert(outSingleThread[0] == 245);
    assert(outSingleThread[1] == 235);
    assert(outSingleThread[2] == 225);
    assert(outSingleThread[3] == 255);

    //серийният и паралелният резултат трябва да са байт по байт еднакви
    assert(outSingleThread == outMultiThread);

    std::cout << "[PASS] testImageFilterCorrectnessAndParallelism\n";
}

int main()
{
    testProtocolValidation();
    testThreadPoolExecution();
    testImageFilterCorrectnessAndParallelism();

    std::cout << "\nAll unit tests passed successfully!\n";
    return 0;
}

// Run program: Ctrl + F5 or Debug > Start Without Debugging menu
// Debug program: F5 or Debug > Start Debugging menu

// Tips for Getting Started: 
//   1. Use the Solution Explorer window to add/manage files
//   2. Use the Team Explorer window to connect to source control
//   3. Use the Output window to see build output and other messages
//   4. Use the Error List window to view errors
//   5. Go to Project > Add New Item to create new code files, or Project > Add Existing Item to add existing code files to the project
//   6. In the future, to open this project again, go to File > Open > Project and select the .sln file
