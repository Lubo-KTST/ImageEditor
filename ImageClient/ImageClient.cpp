// ============================================================================
//  КЛИЕНТ ЗА РАЗПРЕДЕЛЕНА ОБРАБОТКА НА ИЗОБРАЖЕНИЯ (ImageClient)
// ============================================================================
//  Как работи клиентът:
//  1. Приема от конзолата (или през аргументи от командния ред):
//     - Път до входна снимка (напр. input.jpg)
//     - Тип филтър (0=None, 1=Laplace, 2=Gauss, 3=EdgeDetection/Sobel, 4=Invert)
//     - Брой нишки на сървъра (1, 2, 4, 8...)
//     - Име на изходния файл (напр. output.png)
//  2. Зарежда снимката в RAM паметта чрез stb_image.h.
//  3. Свързва се към сървъра (127.0.0.1:8080) с Retry логика (до 3 опита).
//  4. Изпраща RequestHeader + суровите пиксели.
//  5. Получава ResponseHeader + обработените пиксели.
//  6. Записва новата снимка на диска и отпечатва времето за обработка (ms).
// ============================================================================

#define WIN32_LEAN_AND_MEAN
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iostream>
#include <vector>
#include <string>
#include <thread>
#include <chrono>
#include <cstring>

// Тези два макроса са ЗАДЪЛЖИТЕЛНИ точно преди include на stb библиотеките
// (само в един .cpp файл в проекта), за да се компилира кодът им.
#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

#define STB_IMAGE_WRITE_IMPLEMENTATION
#include "stb_image_write.h"

#include "Protocol.h"

#pragma comment(lib, "ws2_32.lib")

// ============================================================================
// Помощна функция 1: Гарантирано изпращане на ВСИЧКИ байтове по TCP
// ============================================================================
// Тъй като TCP е поток от байтове, едно извикване на send() за 20 MB може да
// изпрати само 64 KB. Този цикъл върти send(), докато не изпрати целия буфер.
bool sendAllBytes(SOCKET sock, const uint8_t* dataBuffer, size_t totalBytes) {
    size_t totalSent = 0;
    while (totalSent < totalBytes) {
        int sentNow = send(
            sock,
            reinterpret_cast<const char*>(dataBuffer + totalSent),
            static_cast<int>(totalBytes - totalSent),
            0
        );
        if (sentNow <= 0) {
            return false; // Грешка или прекъсната връзка
        }
        totalSent += sentNow;
    }
    return true;
}

// ============================================================================
// Помощна функция 2: Гарантирано прочитане на ТОЧЕН брой байтове от TCP
// ============================================================================
// Чете на порции от мрежата, докато не запълни целия очакван буфер.
bool receiveAllBytes(SOCKET sock, uint8_t* dataBuffer, size_t totalBytes) {
    size_t totalReceived = 0;
    while (totalReceived < totalBytes) {
        int receivedNow = recv(
            sock,
            reinterpret_cast<char*>(dataBuffer + totalReceived),
            static_cast<int>(totalBytes - totalReceived),
            0
        );
        if (receivedNow <= 0) {
            return false; // 0 = сървърът затвори връзката, < 0 = таймаут или грешка
        }
        totalReceived += receivedNow;
    }
    return true;
}

// ============================================================================
// Помощна функция 3: Свързване със сървъра с Retry логика и Timeouts
// ============================================================================
SOCKET connectWithRetry(const std::string& serverIp, uint16_t port, int maxRetries = 3) {
    for (int attempt = 0; attempt < maxRetries; attempt++) {
        SOCKET clientSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
        if (clientSocket == INVALID_SOCKET) {
            std::cerr << "[Client Error] Failed to create socket.\n";
            return INVALID_SOCKET;
        }

        // Задаваме таймаут от 30 секунди (30 000 ms) за четене и писане по сокета
        // (изискване за надеждност от Секция 5, т. 2)
        //DWORD timeoutMs = 30000;
#ifdef _DEBUG
        DWORD timeoutMs = 3600000; // 1 час при дебъгване
#else
        DWORD timeoutMs = 30000;   // 30 сек в Release
#endif
        setsockopt(clientSocket, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));
        setsockopt(clientSocket, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&timeoutMs), sizeof(timeoutMs));

        sockaddr_in serverAddr{};
        serverAddr.sin_family = AF_INET;
        serverAddr.sin_port = htons(port);

        // Преобразува текстовия IP адрес ("127.0.0.1") в бинарен формат
        if (inet_pton(AF_INET, serverIp.c_str(), &serverAddr.sin_addr) <= 0) {
            std::cerr << "[Client Error] Invalid IP address format.\n";
            closesocket(clientSocket);
            return INVALID_SOCKET;
        }

        std::cout << "[Client] Connecting to " << serverIp << ":" << port
            << " (Attempt " << attempt+1 << "/" << maxRetries << ")...\n";

        if (connect(clientSocket, reinterpret_cast<sockaddr*>(&serverAddr), sizeof(serverAddr)) == 0) {
            std::cout << "[Client] Connected successfully!\n";
            return clientSocket;
        }

        // Ако свързването не успее, затваряме неуспешния сокет и чакаме 1 секунда преди нов опит
        std::cerr << "[Client Warning] Connection failed. Retrying in 1 second...\n";
        closesocket(clientSocket);

        if (attempt < maxRetries-1) {
            std::this_thread::sleep_for(std::chrono::seconds(1));
        }
    }

    return INVALID_SOCKET;
}


bool processSingleImage(const std::string& inputImagePath,
    int filterChoice,
    int threadCount,
    const std::string& outputImagePath,
    const std::string& serverIp) {
    // 1. Зареждане на изображението от диска чрез stb_image
    int width = 0, height = 0, channelsInFile = 0;
    unsigned char* rawPixels = stbi_load(inputImagePath.c_str(), &width, &height, &channelsInFile, NetProtocol::RGB_CHANNELS);

    if (rawPixels == nullptr) {
        std::cerr << "[Client Error] Could not load image: " << inputImagePath
            << " (Reason: " << stbi_failure_reason() << ")\n";
        return false; // Връща false вместо да затваря цялата програма
    }

    uint32_t payloadSize = static_cast<uint32_t>(width) * static_cast<uint32_t>(height) * NetProtocol::RGB_CHANNELS;
    std::cout << "[Client] Loaded image: " << width << "x" << height
        << " (" << (payloadSize / (1024.0 * 1024.0)) << " MB raw RGB data)\n";

    // 2. Подготовка на RequestHeader
    NetProtocol::RequestHeader reqHeader{};
    reqHeader.magic = NetProtocol::magicNumber;
    reqHeader.filterType = static_cast<uint8_t>(filterChoice);
    reqHeader.threadCount = static_cast<uint8_t>(threadCount);
    reqHeader.width = static_cast<uint32_t>(width);
    reqHeader.height = static_cast<uint32_t>(height);
    reqHeader.payloadSize = payloadSize;

    if (!NetProtocol::isValidRequest(reqHeader)) {
        std::cerr << "[Client Error] Invalid parameters (check filter type, thread count, or image size).\n";
        stbi_image_free(rawPixels);
        return false;
    }

    // 3. Инициализация на Winsock
    WSADATA wsaData{};
    if (WSAStartup(MAKEWORD(2, 2), &wsaData) != 0) {
        std::cerr << "[Client Error] WSAStartup failed.\n";
        stbi_image_free(rawPixels);
        return false;
    }

    // 4. Свързване към сървъра
    SOCKET clientSocket = connectWithRetry(serverIp, NetProtocol::defaultPort, 3);
    if (clientSocket == INVALID_SOCKET) {
        std::cerr << "[Client Error] Could not connect to server after 3 attempts.\n";
        stbi_image_free(rawPixels);
        WSACleanup();
        return false;
    }

    auto totalStartTime = std::chrono::high_resolution_clock::now();

    // 5. Изпращане на RequestHeader + суровите пиксели
    std::cout << "[Client] Sending request header and pixel data...\n";
    if (!sendAllBytes(clientSocket, reinterpret_cast<const uint8_t*>(&reqHeader), sizeof(reqHeader)) ||
        !sendAllBytes(clientSocket, rawPixels, payloadSize)) {
        std::cerr << "[Client Error] Failed to send data to server.\n";
        stbi_image_free(rawPixels);
        closesocket(clientSocket);
        WSACleanup();
        return false;
    }

    stbi_image_free(rawPixels);

    // 6. Четене на ResponseHeader от сървъра
    NetProtocol::ResponseHeader respHeader{};
    if (!receiveAllBytes(clientSocket, reinterpret_cast<uint8_t*>(&respHeader), sizeof(respHeader))) {
        std::cerr << "[Client Error] Failed to receive response header (or server timed out).\n";
        closesocket(clientSocket);
        WSACleanup();
        return false;
    }

    if (respHeader.status != NetProtocol::STATUS_OK) {
        std::cerr << "[Server Error] Server rejected the request with status code: "
            << static_cast<int>(respHeader.status) << "\n";
        closesocket(clientSocket);
        WSACleanup();
        return false;
    }

    // 7. Четене на обработените пиксели от сървъра
    std::vector<uint8_t> processedPixels(respHeader.payloadSize);
    if (!receiveAllBytes(clientSocket, processedPixels.data(), respHeader.payloadSize)) {
        std::cerr << "[Client Error] Failed to receive processed image bytes.\n";
        closesocket(clientSocket);
        WSACleanup();
        return false;
    }

    auto totalEndTime = std::chrono::high_resolution_clock::now();
    std::chrono::duration<double, std::milli> totalRoundTripMs = totalEndTime - totalStartTime;

    // 8. Затваряне на мрежовата връзка
    closesocket(clientSocket);
    WSACleanup();

    // 9. Записване на получената картинка като PNG файл
    if (stbi_write_png(outputImagePath.c_str(), respHeader.width, respHeader.height,
        NetProtocol::RGB_CHANNELS, processedPixels.data(),
        respHeader.width * NetProtocol::RGB_CHANNELS) == 0) {
        std::cerr << "[Client Error] Failed to save output image to: " << outputImagePath << "\n";
        return false;
    }

    // 10. Извеждане на резултатите
    std::cout << "\n================ RESULT ================\n";
    std::cout << "Output saved to:         " << outputImagePath << "\n";
    std::cout << "Server Processing Time:  " << respHeader.processingTimeMs << " ms (Pure Algorithm T_p)\n";
    std::cout << "Total Round-Trip Time:   " << totalRoundTripMs.count() << " ms (Network + Server)\n";
    std::cout << "========================================\n";

    return true;
}





int main(int argc, char* argv[]) {

    if (argc >= 5) //bat files 
    {
        std::string serverIp = (argc >= 6) ? argv[5] : "127.0.0.1";
        return processSingleImage(argv[1], std::stoi(argv[2]), std::stoi(argv[3]), argv[4], serverIp) ? 0 : 1;
    }

    //console
    std::string serverIp = "127.0.0.1";
    while (true) {
        std::string inputImagePath;
        std::cout << "\n=== Distributed Image Processing Client ===\n";
        std::cout << "Enter input image path (or type 'exit' to quit): ";
        std::getline(std::cin, inputImagePath);

        if (inputImagePath == "exit") break;

        if (inputImagePath.empty()) continue;

        int filterChoice = 0;
        std::cout << "\nAvailable filters:\n"
            << "  0 - None (Network benchmark only)\n"
            << "  1 - Laplace (Edge sharpening)\n"
            << "  2 - Gaussian Blur (5x5)\n"
            << "  3 - Sobel Edge Detection\n"
            << "  4 - Invert (Negative)\n"
            << "Choose filter (0-4): ";
        std::cin >> filterChoice;

        int threadCount = 1;
        std::cout << "Enter number of server threads (1 - " << (int)NetProtocol::MAX_THREADS << "): ";
        std::cin >> threadCount;

        std::string outputImagePath;
        std::cout << "Enter output image path (e.g. output.png): ";
        std::cin >> outputImagePath;

        std::cin.ignore(10000, '\n'); // Изчиства буфера за следващото завъртане на цикъла

        processSingleImage(inputImagePath, filterChoice, threadCount, outputImagePath, serverIp);
    }

    return 0;
}