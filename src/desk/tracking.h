// SPDX-License-Identifier: GPL-2.0-or-later
#pragma once
#include "LyraEQBackend.h"
#include "camera.h"
#include <array>
#include <cstddef>
#include <cstdint>
#include <future>
#include <memory>
#include <string>

struct Tracking {
    static constexpr std::size_t FaceMeshPoints = 468;
    // A live handle, never a setting on disk, is the user's camera opt-in.
    std::unique_ptr<LyraHeadTracker,decltype(&lyra_head_tracker_destroy)> handle{nullptr,lyra_head_tracker_destroy};
    bool active() const { return bool(handle); }
    std::future<void> closing;
    bool loaded = false, invert = false, flipPreview = true;
    std::array<float, FaceMeshPoints*2> mesh{};
    bool hasMesh = false;
    int camera = 0;
    double fov = 60, multiplier = 2, center = 0, baseFacing = 0;

    enum class Status { Off, Starting, Waiting, Tracking, LowConfidence, Failed };
    Status status = Status::Off;
    std::vector<webcam::Device> devices;
    std::future<std::vector<webcam::Device>> scan;
    uint64_t nextScan = 0;
    std::wstring deviceId, scanError;
    webcam::Preview preview;
    bool previewing = false;
    bool available() const { return size_t(camera)<devices.size() && camera<=15; }
    void scanDevices();
    std::shared_future<void> stopPreview();
    uint64_t nextPoll = 0, syncAt = 0;
    bool hasPose = false;
    double yaw = 0, pitch = 0, roll = 0, rms = 0;
    int step = 0;
    double capturedCenter = 0, leftTurn = 0;
    std::wstring error, summary, displayedError;

    void load();
    bool save() const;
    void stop();
    void sync();
    bool poll();
    void recenter(double angle);
    bool capture();
    double facing() const;
};
