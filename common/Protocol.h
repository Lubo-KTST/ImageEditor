#pragma once
#include <cstdint>

namespace NetProtocol {

    constexpr uint32_t magicNumber = 800564; //moyat fn :)
    constexpr uint16_t defaultPort = 8080;


    //protiv buffer overflow
    constexpr uint32_t MAX_IMAGE_DIMENSION = 10000;
    constexpr uint32_t MAX_PAYLOAD_SIZE = 100 * 1024 * 1024; //max 100 MB
    constexpr uint8_t  MAX_THREADS = 32;
    constexpr uint8_t RGB_CHANNELS = 3;

    enum FilterType : uint8_t {
        FILTER_NONE = 0,
        FILTER_LAPLACE = 1,
        FILTER_GAUSS = 2,
        FILTER_EDGE_DETECTION = 3,
        FILTER_INVERT = 4,
        LAST_FILTER //dobavyam predi tova, za da raboti proverkata
    };

    enum ResponseStatus : uint8_t {
        STATUS_OK = 0,
        STATUS_INVALID_INPUT = 1,
        STATUS_SERVER_ERROR = 2//posle oshte?
    };

    struct RequestHeader {
        uint32_t magic;
        uint8_t  filterType;
        uint8_t  threadCount;
        uint32_t width;
        uint32_t height;
        uint32_t payloadSize;
    };

    struct ResponseHeader {
        uint8_t  status;
        double   processingTimeMs;
        uint32_t width;
        uint32_t height;
        uint32_t payloadSize;
    };

    inline bool isValidRequest(const RequestHeader& req) {
        if (req.magic != magicNumber) return false;
        if (req.filterType < 0 || req.filterType >= LAST_FILTER) return false;
        if (req.threadCount < 1 || req.threadCount > MAX_THREADS) return false;
        if (req.width == 0 || req.height == 0 || req.width > MAX_IMAGE_DIMENSION || req.height > MAX_IMAGE_DIMENSION) return false;

        uint64_t expectedSize = static_cast<uint64_t>(req.width) * req.height * RGB_CHANNELS;
        if (expectedSize > MAX_PAYLOAD_SIZE || req.payloadSize != expectedSize) return false;

        return true;
    }
}