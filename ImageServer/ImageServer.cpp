#define WIN32_LEAN_AND_MEAN //Казва на Windows да не зарежда стари/излишни хедъри, които пречат на Winsock2
#include <winsock2.h>
#include <ws2tcpip.h>
#include <iostream>
#include <vector>
#include <unordered_map>
#include <memory>
#include <mutex>
#include <chrono>
#include <cstring>

#include "Protocol.h"
#include "ThreadPool.h"
#include "ImageFilters.h"

#pragma comment(lib, "ws2_32.lib")

constexpr size_t MAX_CONCURRENT_CLIENTS = 4;

enum class ClientState
{
    READING_HEADER,
    READING_PAYLOAD,
    PROCESSING,
    WRITING_RESPONSE,
    CLOSED
};

struct ClientContext
{
    SOCKET socket = INVALID_SOCKET;
    ClientState state = ClientState::READING_HEADER;

    NetProtocol::RequestHeader requestHeader{};
    std::vector<uint8_t> receiveBuffer;
    size_t totalBytesReceived = 0;

    std::vector<uint8_t> sendBuffer;
    size_t totalBytesSent = 0;

    std::chrono::steady_clock::time_point lastActivityTime;

    explicit ClientContext(SOCKET s)
        : socket(s),
        receiveBuffer(sizeof(NetProtocol::RequestHeader)),
        lastActivityTime(std::chrono::steady_clock::now())
    {
    }
};

bool setNonBlocking(SOCKET sock)
{
    u_long mode = 1; //1 = non-blocking, 0 = blocking
    return ioctlsocket(sock, FIONBIO, &mode) == 0;
}

void prepareErrorResponse(ClientContext& client, NetProtocol::ResponseStatus errorStatus)
{
    NetProtocol::ResponseHeader resp{};
    resp.status = errorStatus;
    resp.processingTimeMs = 0.0;
    resp.width = 0;
    resp.height = 0;
    resp.payloadSize = 0;

    client.sendBuffer.resize(sizeof(NetProtocol::ResponseHeader));
    std::memcpy(client.sendBuffer.data(), &resp, sizeof(NetProtocol::ResponseHeader));
    client.totalBytesSent = 0;
    client.state = ClientState::WRITING_RESPONSE;
}

int main()
{
    //1. Инициализация на Winsock
    WSADATA wsaData;
    int iResult = WSAStartup(MAKEWORD(2, 2), &wsaData);
    if (iResult != 0)
    {
        std::cerr << "[Error] WSAStartup failed!\n";
        return 1;
    }

    //2. Създава главния слушащ TCP сокет
    SOCKET listenSocket = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (listenSocket == INVALID_SOCKET)
    {
        std::cerr << "[Error] Failed to create listen socket.\n";
        WSACleanup();
        return 1;
    }
    if (!setNonBlocking(listenSocket))
    {
        std::cerr << "[Error] Failed to set listen socket to non-blocking.\n";
        closesocket(listenSocket);
        WSACleanup();
        return 1;
    }

    //3. Свързване на сокета към IP адрес и порт (Bind)
    sockaddr_in serverAddr{};
    serverAddr.sin_family = AF_INET;
    serverAddr.sin_addr.s_addr = INADDR_ANY;
    serverAddr.sin_port = htons(NetProtocol::defaultPort);

    if (bind(listenSocket, reinterpret_cast<sockaddr*>(&serverAddr), sizeof(serverAddr)) == SOCKET_ERROR)
    {
        std::cerr << "[Error] Bind failed on port " << NetProtocol::defaultPort << "\n";
        closesocket(listenSocket);
        WSACleanup();
        return 1;
    }

    //4. Започваме да слушаме за входящи връзки
    if (listen(listenSocket, SOMAXCONN) == SOCKET_ERROR)
    {
        std::cerr << "[Error] Listen failed.\n";
        closesocket(listenSocket);
        WSACleanup();
        return 1;
    }

    ThreadPool clientPool(MAX_CONCURRENT_CLIENTS);
    ThreadPool pixelWorkerPool(NetProtocol::MAX_THREADS);

    std::unordered_map<SOCKET, std::shared_ptr<ClientContext>> clients;
    std::mutex clientsMutex; //пази достъпа до clients между Reactor-а и Worker-ите

#ifdef _DEBUG
    constexpr int TIMEOUT_SECONDS = 3600;
#else
    constexpr int TIMEOUT_SECONDS = 30;
#endif

    std::cout << "------- Image Processing Reactor Server started on port " << NetProtocol::defaultPort << " -------\n";

    //5. Главен Reactor цикъл
    while (true)
    {
        std::vector<WSAPOLLFD> pollFds;
        pollFds.push_back({ listenSocket, POLLIN, 0 });

        //слагаме активните клиенти в pollFds
        {
            std::lock_guard<std::mutex> lock(clientsMutex);
            for (const auto& pair : clients)
            {
                SOCKET clientSock = pair.first;
                const auto& ctx = pair.second;

                if (ctx->state == ClientState::READING_HEADER || ctx->state == ClientState::READING_PAYLOAD)
                {
                    pollFds.push_back({ clientSock, POLLIN, 0 }); //четем
                }
                else if (ctx->state == ClientState::WRITING_RESPONSE)
                {
                    pollFds.push_back({ clientSock, POLLOUT, 0 }); //готови за пращане
                }
            }
        }

        int readyEvents = WSAPoll(pollFds.data(), static_cast<ULONG>(pollFds.size()), 50);
        if (readyEvents == SOCKET_ERROR)
        {
            std::cerr << "[Error] WSAPoll failed: " << WSAGetLastError() << "\n";
            break;
        }

        //А) Проверка за нов клиент
        if (pollFds[0].revents & POLLIN)
        {
            SOCKET newClientSock = accept(listenSocket, nullptr, nullptr);
            if (newClientSock != INVALID_SOCKET)
            {
                setNonBlocking(newClientSock);
                std::lock_guard<std::mutex> lock(clientsMutex);
                clients[newClientSock] = std::make_shared<ClientContext>(newClientSock);
                std::cout << "[Reactor] New client connected (Socket: " << newClientSock << ")\n";
            }
        }

        //Б) Обработва свързаните клиенти
        for (size_t i = 1; i < pollFds.size(); ++i)
        {
            SOCKET clientSock = pollFds[i].fd;
            SHORT revents = pollFds[i].revents;
            if (revents == 0) continue; //няма събитие за този клиент

            std::shared_ptr<ClientContext> ctx;
            {
                std::lock_guard<std::mutex> lock(clientsMutex);
                auto it = clients.find(clientSock);
                if (it == clients.end()) continue;
                ctx = it->second;
            }

            //проверка за разкачане
            if (revents & (POLLERR | POLLHUP | POLLNVAL))
            {
                std::cout << "[Reactor] Client disconnected abruptly (Socket: " << clientSock << ")\n";
                ctx->state = ClientState::CLOSED;
                continue;
            }

            //четене от клиент
            if (revents & POLLIN)
            {
                size_t bytesLeftToRead = ctx->receiveBuffer.size() - ctx->totalBytesReceived;
                int bytesRead = recv(clientSock,
                    reinterpret_cast<char*>(ctx->receiveBuffer.data() + ctx->totalBytesReceived),
                    static_cast<int>(bytesLeftToRead),
                    0);

                if (bytesRead <= 0)
                {
                    //0 е чисто затваряне от клиента, < 0 е грешка
                    if (bytesRead == 0 || WSAGetLastError() != WSAEWOULDBLOCK)
                    {
                        ctx->state = ClientState::CLOSED;
                    }
                    continue;
                }

                ctx->totalBytesReceived += bytesRead;
                ctx->lastActivityTime = std::chrono::steady_clock::now();

                //ако сме прочели хедъра и е валиден, разширяваме за тялото
                if (ctx->state == ClientState::READING_HEADER &&
                    ctx->totalBytesReceived == sizeof(NetProtocol::RequestHeader))
                {
                    std::memcpy(&ctx->requestHeader, ctx->receiveBuffer.data(), sizeof(NetProtocol::RequestHeader));

                    if (!NetProtocol::isValidRequest(ctx->requestHeader))
                    {
                        std::cerr << "[Security] Invalid request header from Socket " << clientSock << "! Rejecting.\n";
                        prepareErrorResponse(*ctx, NetProtocol::STATUS_INVALID_INPUT);
                        continue;
                    }

                    ctx->receiveBuffer.resize(sizeof(NetProtocol::RequestHeader) + ctx->requestHeader.payloadSize);
                    ctx->state = ClientState::READING_PAYLOAD;
                }

                //ако сме прочели картинката, пращаме в ThreadPool
                if (ctx->state == ClientState::READING_PAYLOAD &&
                    ctx->totalBytesReceived == ctx->receiveBuffer.size())
                {
                    ctx->state = ClientState::PROCESSING;
                    std::cout << "[Reactor] Received full image (" << ctx->requestHeader.width << "x"
                        << ctx->requestHeader.height << ", threads=" << (int)ctx->requestHeader.threadCount
                        << "). Dispatching to ThreadPool...\n";

                    clientPool.enqueue([ctx, &pixelWorkerPool, &clientsMutex]()
                        {
                            std::vector<uint8_t> inputPixels(
                                ctx->receiveBuffer.begin() + sizeof(NetProtocol::RequestHeader),
                                ctx->receiveBuffer.end()
                            );

                            ctx->receiveBuffer.clear(); //чистим входния буфер
                            ctx->receiveBuffer.shrink_to_fit();

                            std::vector<uint8_t> outputPixels;

                            double elapsedMs = ImageFilters::processImage(
                                ctx->requestHeader.filterType,
                                ctx->requestHeader.threadCount,
                                inputPixels,
                                outputPixels,
                                ctx->requestHeader.width,
                                ctx->requestHeader.height,
                                pixelWorkerPool
                            );

                            //подготвяме отговора
                            NetProtocol::ResponseHeader resp{};
                            resp.status = NetProtocol::STATUS_OK;
                            resp.processingTimeMs = elapsedMs;
                            resp.width = ctx->requestHeader.width;
                            resp.height = ctx->requestHeader.height;
                            resp.payloadSize = static_cast<uint32_t>(outputPixels.size());

                            std::vector<uint8_t> finalResponse(sizeof(NetProtocol::ResponseHeader) + outputPixels.size());
                            std::memcpy(finalResponse.data(), &resp, sizeof(NetProtocol::ResponseHeader));
                            std::memcpy(finalResponse.data() + sizeof(NetProtocol::ResponseHeader), outputPixels.data(), outputPixels.size());

                            //предаваме готовия буфер обратно на Reactor-а
                            std::lock_guard<std::mutex> lock(clientsMutex);
                            ctx->sendBuffer = std::move(finalResponse);
                            ctx->totalBytesSent = 0;
                            ctx->lastActivityTime = std::chrono::steady_clock::now();
                            ctx->state = ClientState::WRITING_RESPONSE;

                            std::cout << "[Worker] Finished processing in " << elapsedMs << " ms.\n";
                        });
                }
            }

            //праща на клиент
            if (revents & POLLOUT)
            {
                size_t bytesLeftToSend = ctx->sendBuffer.size() - ctx->totalBytesSent;
                int bytesSent = send(clientSock,
                    reinterpret_cast<const char*>(ctx->sendBuffer.data() + ctx->totalBytesSent),
                    static_cast<int>(bytesLeftToSend),
                    0);

                if (bytesSent <= 0)
                {
                    if (WSAGetLastError() != WSAEWOULDBLOCK)
                    {
                        ctx->state = ClientState::CLOSED;
                    }
                    continue;
                }

                ctx->totalBytesSent += bytesSent;
                ctx->lastActivityTime = std::chrono::steady_clock::now();

                if (ctx->totalBytesSent == ctx->sendBuffer.size())
                {
                    std::cout << "[Reactor] Response sent completely to Socket " << clientSock << ". Closing.\n";
                    ctx->state = ClientState::CLOSED;
                }
            }
        }

        //В) махане на клиенти
        {
            auto now = std::chrono::steady_clock::now();
            std::lock_guard<std::mutex> lock(clientsMutex);

            for (auto it = clients.begin(); it != clients.end(); )
            {
                auto& ctx = it->second;
                auto idleSeconds = std::chrono::duration_cast<std::chrono::seconds>(now - ctx->lastActivityTime).count();

                if (ctx->state != ClientState::PROCESSING && idleSeconds > TIMEOUT_SECONDS)
                {
                    std::cout << "[Reactor] Client timed out (Socket: " << it->first << "). Closing.\n";
                    ctx->state = ClientState::CLOSED;
                }

                if (ctx->state == ClientState::CLOSED)
                {
                    closesocket(it->first);
                    it = clients.erase(it);
                }
                else
                {
                    ++it;
                }
            }
        }
    }

    closesocket(listenSocket);
    WSACleanup();
    return 0;
}