#pragma once

#ifdef _WIN32
#include <cstdint>
#include <atomic>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

class CameraCapture {
public:
    CameraCapture() = default;
    ~CameraCapture();

    bool start(std::string& error, unsigned int deviceIndex, unsigned int outputFormat, unsigned int resolutionIndex);
    bool takeLatestFrame(std::vector<std::uint8_t>& rgba);
    static std::vector<std::string> enumerateDevices();
    void stop();
    unsigned int width() const { return m_width; }
    unsigned int height() const { return m_height; }
    unsigned int outputWidth() const { return m_outputWidth; }
    unsigned int outputHeight() const { return m_outputHeight; }

private:
    struct Impl;
    Impl* m_impl = nullptr;
    unsigned int m_width = 0;
    unsigned int m_height = 0;
    unsigned int m_outputWidth = 320;
    unsigned int m_outputHeight = 180;
    std::atomic_bool m_workerRunning = false;
    std::thread m_worker;
    std::mutex m_frameMutex;
    std::vector<std::uint8_t> m_latestFrame;
    bool m_hasLatestFrame = false;
    bool readFrame(std::vector<std::uint8_t>& rgba);
};
#endif
