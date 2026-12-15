#pragma once
#include <vector>
#include <cstdint>
#include <cmath>
#include <chrono>
#include <algorithm>
#include "Protocol.h"
#include "ThreadPool.h"

/*
pixelIndex = (y * imageWidth + x) * NetProtocol::RGB_CHANNELS

Включени алгоритми и времева сложност (при ширина W, височина H и ядро KxK):
1. FILTER_NONE (Без промяна):
   - Директно копира байтовете от входа към изхода (тества скоростта на мрежата).
   - Сложност: O(W * H)

2. FILTER_INVERT (Негатив):
   - Поточкова операция: newColor = 255 - oldColor.
   - Сложност: O(W * H)

3. FILTER_LAPLACE (Дискретен оператор на Лаплас - 3x3 конволюция):
   - Използва 3x3 ядро с тегло 8 в центъра и -1 за 8-те съседа.
   - При еднакви цветове сумата е ~0 (черно), а при резки граници се получават ярки контури.
   - Сложност: O(9 * W * H) = O(W * H)

4. FILTER_GAUSS (Gaussian Blur - 5x5 конволюция):
   - Изглажда изображението и премахва шума чрез среднопретеглена сума на 25 съседа.
   - Сумата се дели на 273 (сбора на теглата), за да се запази яркостта.
   - Сложност: O(25 * W * H) = O(W * H) (най-тежкият алгоритъм, идеален за Speedup тестове)

5. FILTER_EDGE_DETECTION (Оператор на Собел / Sobel - 3x3 конволюция):
   - Превръща съседните 9 пиксела в яркост (Luminance = 0.299*R + 0.587*G + 0.114*B).
   - Умножава ги с две 3x3 матрици за хоризонтален (Gx) и вертикален (Gy) градиент.
   - Намира силата на ръба по Питагоровата теорема: sqrt(Gx^2 + Gy^2).
   - Сложност: O(9 * W * H) = O(W * H)
*/

class ImageFilters
{


private:

    static inline uint8_t properValue(int value)
    {
        if (value < 0) return 0;
        if (value > 255) return 255;
        return static_cast<uint8_t>(value);
    }

    static inline int properCoordinate(int coordinate, uint32_t maxLimit)
    {
        if (coordinate < 0) return 0;
        if (coordinate >= static_cast<int>(maxLimit)) return static_cast<int>(maxLimit) - 1;
        return coordinate;
    }

    //1. FILTER_NONE
    static void applyNoFilterRange(const std::vector<uint8_t>& inputPixels,
        std::vector<uint8_t>& outputPixels,
        uint32_t imageWidth,
        uint32_t startRow,
        uint32_t endRow)
    {
        size_t startByteIndex = static_cast<size_t>(startRow) * imageWidth * NetProtocol::RGB_CHANNELS;
        size_t endByteIndex = static_cast<size_t>(endRow) * imageWidth * NetProtocol::RGB_CHANNELS;
        std::copy(inputPixels.begin() + startByteIndex,
            inputPixels.begin() + endByteIndex,
            outputPixels.begin() + startByteIndex);
    }

    //2. FILTER_INVERT
    static void applyInvertFilterRange(const std::vector<uint8_t>& inputPixels,
        std::vector<uint8_t>& outputPixels,
        uint32_t imageWidth,
        uint32_t startRow,
        uint32_t endRow)
    {
        for (uint32_t row = startRow; row < endRow; ++row)
        {
            for (uint32_t col = 0; col < imageWidth; ++col)
            {
                size_t pixelIndex = (static_cast<size_t>(row) * imageWidth + col) * NetProtocol::RGB_CHANNELS;
                outputPixels[pixelIndex] = 255 - inputPixels[pixelIndex];         //R
                outputPixels[pixelIndex + 1] = 255 - inputPixels[pixelIndex + 1]; //G
                outputPixels[pixelIndex + 2] = 255 - inputPixels[pixelIndex + 2]; //B
            }
        }
    }

    //3. FILTER_LAPLACE: 3x3 конволюция с ядро на Лаплас за изостряне на контури
    static void applyLaplaceFilterRange(const std::vector<uint8_t>& inputPixels,
        std::vector<uint8_t>& outputPixels,
        uint32_t imageWidth,
        uint32_t imageHeight,
        uint32_t startRow,
        uint32_t endRow)
    {
        static const int laplaceKernel[3][3] =
        {
            { -1, -1, -1 },
            { -1,  8, -1 },
            { -1, -1, -1 }
        };

        for (uint32_t row = startRow; row < endRow; ++row)
        {
            for (uint32_t col = 0; col < imageWidth; ++col)
            {
                int redChannelSum = 0;
                int greenChannelSum = 0;
                int blueChannelSum = 0;

                //обхождаме 3x3 околността на текущия пиксел
                for (int kernelOffsetY = -1; kernelOffsetY <= 1; ++kernelOffsetY)
                {
                    int neighborRow = properCoordinate(static_cast<int>(row) + kernelOffsetY, imageHeight);

                    for (int kernelOffsetX = -1; kernelOffsetX <= 1; ++kernelOffsetX)
                    {
                        int neighborCol = properCoordinate(static_cast<int>(col) + kernelOffsetX, imageWidth);

                        size_t neighborPixelIndex = (static_cast<size_t>(neighborRow) * imageWidth + neighborCol) * NetProtocol::RGB_CHANNELS;
                        int kernelWeight = laplaceKernel[kernelOffsetY + 1][kernelOffsetX + 1];

                        redChannelSum += inputPixels[neighborPixelIndex] * kernelWeight;
                        greenChannelSum += inputPixels[neighborPixelIndex + 1] * kernelWeight;
                        blueChannelSum += inputPixels[neighborPixelIndex + 2] * kernelWeight;
                    }
                }

                size_t outputPixelIndex = (static_cast<size_t>(row) * imageWidth + col) * NetProtocol::RGB_CHANNELS;
                outputPixels[outputPixelIndex] = properValue(redChannelSum);
                outputPixels[outputPixelIndex + 1] = properValue(greenChannelSum);
                outputPixels[outputPixelIndex + 2] = properValue(blueChannelSum);
            }
        }
    }

    //4. FILTER_GAUSS: 5x5 Гаусово замъгляване
    static void applyGaussianBlurRange(const std::vector<uint8_t>& inputPixels,
        std::vector<uint8_t>& outputPixels,
        uint32_t imageWidth,
        uint32_t imageHeight,
        uint32_t startRow,
        uint32_t endRow)
    {
        static const int gaussianKernel[5][5] =
        {
            { 1,  4,  7,  4, 1 },
            { 4, 16, 26, 16, 4 },
            { 7, 26, 41, 26, 7 },
            { 4, 16, 26, 16, 4 },
            { 1,  4,  7,  4, 1 }
        };
        const int kernelTotalWeight = 273;

        for (uint32_t row = startRow; row < endRow; ++row)
        {
            for (uint32_t col = 0; col < imageWidth; ++col)
            {
                int weightedRedSum = 0;
                int weightedGreenSum = 0;
                int weightedBlueSum = 0;

                //обхождаме 5x5 околността на текущия пиксел
                for (int kernelOffsetY = -2; kernelOffsetY <= 2; ++kernelOffsetY)
                {
                    int neighborRow = properCoordinate(static_cast<int>(row) + kernelOffsetY, imageHeight);

                    for (int kernelOffsetX = -2; kernelOffsetX <= 2; ++kernelOffsetX)
                    {
                        int neighborCol = properCoordinate(static_cast<int>(col) + kernelOffsetX, imageWidth);

                        size_t neighborPixelIndex = (static_cast<size_t>(neighborRow) * imageWidth + neighborCol) * NetProtocol::RGB_CHANNELS;
                        int kernelWeight = gaussianKernel[kernelOffsetY + 2][kernelOffsetX + 2];

                        weightedRedSum += inputPixels[neighborPixelIndex] * kernelWeight;
                        weightedGreenSum += inputPixels[neighborPixelIndex + 1] * kernelWeight;
                        weightedBlueSum += inputPixels[neighborPixelIndex + 2] * kernelWeight;
                    }
                }

                //нормализираме сумата чрез делене на общото тегло (273)
                size_t outputPixelIndex = (static_cast<size_t>(row) * imageWidth + col) * NetProtocol::RGB_CHANNELS;
                outputPixels[outputPixelIndex] = properValue(weightedRedSum / kernelTotalWeight);
                outputPixels[outputPixelIndex + 1] = properValue(weightedGreenSum / kernelTotalWeight);
                outputPixels[outputPixelIndex + 2] = properValue(weightedBlueSum / kernelTotalWeight);
            }
        }
    }

    //5. FILTER_EDGE_DETECTION: оператор на Собел (Sobel) за откриване на ръбове
    static void applySobelEdgeDetectionRange(const std::vector<uint8_t>& inputPixels,
        std::vector<uint8_t>& outputPixels,
        uint32_t imageWidth,
        uint32_t imageHeight,
        uint32_t startRow,
        uint32_t endRow)
    {
        static const int sobelHorizontalKernel[3][3] =
        {
            { -1, 0, 1 },
            { -2, 0, 2 },
            { -1, 0, 1 }
        };
        static const int sobelVerticalKernel[3][3] =
        {
            { -1, -2, -1 },
            {  0,  0,  0 },
            {  1,  2,  1 }
        };

        for (uint32_t row = startRow; row < endRow; ++row)
        {
            for (uint32_t col = 0; col < imageWidth; ++col)
            {
                int horizontalGradient = 0;
                int verticalGradient = 0;

                for (int kernelOffsetY = -1; kernelOffsetY <= 1; ++kernelOffsetY)
                {
                    int neighborRow = properCoordinate(static_cast<int>(row) + kernelOffsetY, imageHeight);

                    for (int kernelOffsetX = -1; kernelOffsetX <= 1; ++kernelOffsetX)
                    {
                        int neighborCol = properCoordinate(static_cast<int>(col) + kernelOffsetX, imageWidth);

                        size_t neighborPixelIndex = (static_cast<size_t>(neighborRow) * imageWidth + neighborCol) * NetProtocol::RGB_CHANNELS;

                        //изчисляваме яркостта на съседния пиксел (стандартна формула за Luminance)
                        int pixelBrightness = static_cast<int>(
                            0.299 * inputPixels[neighborPixelIndex] +
                            0.587 * inputPixels[neighborPixelIndex + 1] +
                            0.114 * inputPixels[neighborPixelIndex + 2]
                            );

                        horizontalGradient += pixelBrightness * sobelHorizontalKernel[kernelOffsetY + 1][kernelOffsetX + 1];
                        verticalGradient += pixelBrightness * sobelVerticalKernel[kernelOffsetY + 1][kernelOffsetX + 1];
                    }
                }

                //обща сила на ръба (дължина на градиентния вектор)
                int edgeMagnitude = static_cast<int>(
                    std::sqrt(horizontalGradient * horizontalGradient + verticalGradient * verticalGradient)
                    );
                uint8_t edgeIntensity = properValue(edgeMagnitude);

                //записваме една и съща стойност в R, G и B
                size_t outputPixelIndex = (static_cast<size_t>(row) * imageWidth + col) * NetProtocol::RGB_CHANNELS;
                outputPixels[outputPixelIndex] = edgeIntensity;
                outputPixels[outputPixelIndex + 1] = edgeIntensity;
                outputPixels[outputPixelIndex + 2] = edgeIntensity;
            }
        }
    }

    static void processImageSlice(uint8_t filterType,
        const std::vector<uint8_t>& inputPixels,
        std::vector<uint8_t>& outputPixels,
        uint32_t imageWidth,
        uint32_t imageHeight,
        uint32_t startRow,
        uint32_t endRow)
    {
        switch (filterType)
        {
        case NetProtocol::FILTER_NONE:
            applyNoFilterRange(inputPixels, outputPixels, imageWidth, startRow, endRow);
            break;
        case NetProtocol::FILTER_LAPLACE:
            applyLaplaceFilterRange(inputPixels, outputPixels, imageWidth, imageHeight, startRow, endRow);
            break;
        case NetProtocol::FILTER_GAUSS:
            applyGaussianBlurRange(inputPixels, outputPixels, imageWidth, imageHeight, startRow, endRow);
            break;
        case NetProtocol::FILTER_EDGE_DETECTION:
            applySobelEdgeDetectionRange(inputPixels, outputPixels, imageWidth, imageHeight, startRow, endRow);
            break;
        case NetProtocol::FILTER_INVERT:
            applyInvertFilterRange(inputPixels, outputPixels, imageWidth, startRow, endRow);
            break;
        }
    }

public:
    //стартира таймера, разпределя хоризонталните ленти между нишките и връща времето в ms
    static double processImage(uint8_t filterType,
        uint8_t threadCount,
        const std::vector<uint8_t>& inputPixels,
        std::vector<uint8_t>& outputPixels,
        uint32_t imageWidth,
        uint32_t imageHeight,
        ThreadPool& workerPool)
    {
        outputPixels.resize(inputPixels.size());

        auto startTime = std::chrono::high_resolution_clock::now();

        if (threadCount <= 1 || imageHeight < threadCount)
        {
            //сериен режим (T1): изпълнява се директно без ThreadPool овърхед
            processImageSlice(filterType, inputPixels, outputPixels, imageWidth, imageHeight, 0, imageHeight);
        }
        else
        {
            //паралелен режим (Tp): разделяме редовете по равно между нишките
            std::vector<std::future<void>> sliceFutures;
            sliceFutures.reserve(threadCount);

            uint32_t baseRowsPerThread = imageHeight / threadCount;
            uint32_t remainingRows = imageHeight % threadCount;
            uint32_t currentStartRow = 0;

            for (uint8_t threadIndex = 0; threadIndex < threadCount; ++threadIndex)
            {
                //първите remainingRows нишки получават по 1 допълнителен ред при неточно деление
                uint32_t sliceHeight = baseRowsPerThread + (threadIndex < remainingRows ? 1 : 0);
                uint32_t sliceEndRow = currentStartRow + sliceHeight;

                sliceFutures.push_back(workerPool.enqueue([=, &inputPixels, &outputPixels]()
                    {
                        processImageSlice(filterType, inputPixels, outputPixels, imageWidth, imageHeight, currentStartRow, sliceEndRow);
                    }));

                currentStartRow = sliceEndRow;
            }

            //изчакваме всички
            for (auto& futureTask : sliceFutures)
            {
                futureTask.get();
            }
        }

        auto endTime = std::chrono::high_resolution_clock::now();
        std::chrono::duration<double, std::milli> elapsedMilliseconds = endTime - startTime;
        return elapsedMilliseconds.count();
    }
};