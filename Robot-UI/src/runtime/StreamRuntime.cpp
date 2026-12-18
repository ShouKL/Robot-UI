// ==========================================================================
// StreamRuntime.cpp — 图传引擎（GStreamer 生命周期）
// --------------------------------------------------------------------------
// 从 model/Stream.cpp 迁出：拉流、解码链、重连、appsink 取帧都在这里。
// 数据字段与序列化仍留在 model/Stream（LiveStream 的声明在 model/Stream.h）。
// ==========================================================================
#include "..\model\Stream.h"
#include "..\core\RuntimeManager.h"
#include "RuntimeBackends.h"

#include "Walnut/Image.h"
#include "../../../Walnut/vendor/stb_image/stb_image.h"

#include <gst/gst.h>
#include <gst/app/gstappsink.h>

#include <algorithm>
#include <chrono>
#include <cstring>
#include <string>
#include <thread>

void* LiveStream::GetDescriptorSet() const
{
    return m_image ? m_image->GetDescriptorSet() : nullptr;
}
bool LiveStream::Open(std::stop_token stop)
{
    if (stop.stop_requested())
    {
        SetError("Cancelled");
        return false;
    }
    if (!IsGstAvailable())
    {
        SetError("GStreamer not available (init failed at startup)");
        return false;
    }
    SetError("");
    m_sampleSeen = false;
    std::string fullPipeline = BuildPipelineString();
    GError* error = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_pipeMutex);
        m_pipeline = gst_parse_launch(fullPipeline.c_str(), &error);
    }
    if (error || !m_pipeline) {
        if (error) {
            SetError(error->message);
            g_error_free(error);
        }
        return false;
    }
    {
        std::lock_guard<std::mutex> lock(m_pipeMutex);
        GstElement* sink = gst_bin_get_by_name(GST_BIN(m_pipeline), "mysink");
        if (sink) {
            g_signal_connect(sink, "new-sample", G_CALLBACK(OnNewSample), this);
            gst_object_unref(sink);
        }
    }

    const GstStateChangeReturn stateRet = [&] {
        std::lock_guard<std::mutex> lock(m_pipeMutex);
        return gst_element_set_state(m_pipeline, GST_STATE_PLAYING);
    }();

    GstBus* bus = nullptr;
    {
        std::lock_guard<std::mutex> lock(m_pipeMutex);
        if (!m_pipeline)
            return false;
        bus = gst_pipeline_get_bus(GST_PIPELINE(m_pipeline));
    }

    auto teardown = [&](bool clearImage) {
        if (bus) { gst_object_unref(bus); bus = nullptr; }
        std::lock_guard<std::mutex> lock(m_pipeMutex);
        if (m_pipeline) {
            GstElement* sink = gst_bin_get_by_name(GST_BIN(m_pipeline), "mysink");
            if (sink) {
                g_signal_handlers_disconnect_by_data(sink, this);
                gst_object_unref(sink);
            }
            gst_element_set_state(m_pipeline, GST_STATE_NULL);
            gst_object_unref(m_pipeline);
            m_pipeline = nullptr;
        }
        if (clearImage) m_clearImage = true;
    };

    if (stateRet == GST_STATE_CHANGE_FAILURE) {
        teardown(false);
        SetError("Pipeline state change failed (PLAYING)");
        return false;
    }

    // 先走一次短等待；不要用 5s 阻塞，否则用户点“取消连接”会被卡住。
    {
        GstState reached = GST_STATE_VOID_PENDING, pending = GST_STATE_VOID_PENDING;
        const GstStateChangeReturn waitRet = gst_element_get_state(
            m_pipeline, &reached, &pending, 200 * GST_MSECOND);
        if (waitRet == GST_STATE_CHANGE_SUCCESS && reached == GST_STATE_PLAYING) {
            gst_object_unref(bus);
            return true;
        }
    }

    // 专业做法：同时观察 pipeline 状态、ASYNC_DONE 和 appsink 第一帧，
    // 不依赖某一条 STATE_CHANGED 消息；超时只重试，不销毁最后一帧。
    const GstClockTime deadline = gst_clock_get_time(gst_system_clock_obtain()) + 5 * GST_SECOND;
    while (!stop.stop_requested()) {
        if (m_sampleSeen.load()) {
            gst_object_unref(bus);
            return true;
        }

        GstState cur = GST_STATE_VOID_PENDING, pending = GST_STATE_VOID_PENDING;
        const GstStateChangeReturn sr = [&] {
            std::lock_guard<std::mutex> lock(m_pipeMutex);
            return m_pipeline ? gst_element_get_state(m_pipeline, &cur, &pending, 0)
                              : GST_STATE_CHANGE_FAILURE;
        }();
        if (sr == GST_STATE_CHANGE_FAILURE) {
            teardown(false);
            SetError("Pipeline state failed");
            return false;
        }
        if (cur == GST_STATE_PLAYING) {
            gst_object_unref(bus);
            return true;
        }

        if (gst_clock_get_time(gst_system_clock_obtain()) >= deadline)
            break;

        GstMessage* msg = gst_bus_timed_pop_filtered(
            bus, 50 * GST_MSECOND,
            (GstMessageType)(GST_MESSAGE_ERROR | GST_MESSAGE_EOS |
                             GST_MESSAGE_ASYNC_DONE | GST_MESSAGE_STATE_CHANGED));
        if (!msg)
            continue;

        const GstMessageType type = GST_MESSAGE_TYPE(msg);
        if (type == GST_MESSAGE_ERROR) {
            GError* err = nullptr;
            gchar* debug = nullptr;
            gst_message_parse_error(msg, &err, &debug);
            SetError(err ? err->message : "Unknown error");
            if (err) g_error_free(err);
            if (debug) g_free(debug);
            gst_message_unref(msg);
            teardown(true);
            return false;
        }
        if (type == GST_MESSAGE_EOS) {
            SetError("Unexpected end of stream during connect");
            gst_message_unref(msg);
            teardown(true);
            return false;
        }
        if (type == GST_MESSAGE_ASYNC_DONE) {
            GstState asyncState = GST_STATE_VOID_PENDING;
            GstState asyncPending = GST_STATE_VOID_PENDING;
            if (m_pipeline)
                gst_element_get_state(m_pipeline, &asyncState, &asyncPending, 0);
            gst_message_unref(msg);
            if (asyncState == GST_STATE_PLAYING) {
                gst_object_unref(bus);
                return true;
            }
            continue;
        }
        if (type == GST_MESSAGE_STATE_CHANGED && GST_MESSAGE_SRC(msg) == GST_OBJECT(m_pipeline)) {
            GstState oldState = GST_STATE_VOID_PENDING;
            GstState newState = GST_STATE_VOID_PENDING;
            GstState pendingState = GST_STATE_VOID_PENDING;
            gst_message_parse_state_changed(msg, &oldState, &newState, &pendingState);
            gst_message_unref(msg);
            if (newState == GST_STATE_PLAYING) {
                gst_object_unref(bus);
                return true;
            }
            continue;
        }
        gst_message_unref(msg);
    }

    teardown(false);
    if (stop.stop_requested()) {
        SetError("Cancelled");
        return false;
    }
    SetError("Connection timeout — no response from camera");
    return false;
}
void LiveStream::StopConnectThread()
{
    if (m_connectThread.joinable())
    {
        m_connectThread.request_stop();
        m_connectThread.join();
    }
}
void LiveStream::TryOpen(int maxRetries, int intervalMs)
{
    const StreamState state = State();
    if (state == StreamState::Connecting || state == StreamState::Connected
        || state == StreamState::Closing)
        return;

    StopConnectThread();
    m_state.store(StreamState::Connecting, std::memory_order_release);
    const int totalAttempts = std::max(1, maxRetries + 1);
    m_connectTotal = totalAttempts;
    m_connectAttempt = 0;
    m_connectingStart = std::chrono::steady_clock::now();
    isStreaming = false;
    m_currentFPS = 0;
    m_frameCount = 0;
    m_lastFpsTime = 0.0;

    WL_INFO_TAG("LIVESTREAM", "Connecting to rtsp://{}:{} (max {} attempts)...",
        ip, port, totalAttempts);
    m_connectThread = std::jthread([this, totalAttempts, intervalMs](std::stop_token stop) {
        ConnectLoop(stop, totalAttempts, intervalMs);
    });
}
void LiveStream::ConnectLoop(std::stop_token stop, int totalAttempts, int intervalMs)
{
    const bool udp = (protocol == TransportProto::UDP);
    const int attempts = udp ? 1 : std::max(1, totalAttempts);
    if (udp)
        m_connectTotal = 1;

    for (int attempt = 1; attempt <= attempts; ++attempt)
    {
        if (stop.stop_requested())
        {
            m_state.store(StreamState::Idle, std::memory_order_release);
            m_connectAttempt = 0;
            isStreaming = false;
            return;
        }

        m_connectAttempt = attempt;
        WL_INFO_TAG("LIVESTREAM", "  Attempt {} of {}...", attempt, attempts);
        bool ok = Open(stop);

        if (stop.stop_requested())
        {
            CloseInternal(50 * GST_MSECOND);
            m_clearImage = true;
            m_state.store(StreamState::Idle, std::memory_order_release);
            m_connectAttempt = 0;
            isStreaming = false;
            return;
        }

        if (ok)
        {
            // 已经收到首帧就是稳定连接，不再等 500ms 的 bus 稳定性窗口
            if (m_sampleSeen.load())
            {
                WL_INFO_TAG("LIVESTREAM", "  Attempt {} of {} OK (first frame)", attempt, attempts);
                m_state.store(StreamState::Connected, std::memory_order_release);
                isStreaming = true;
                m_wasStreaming = true;
                m_connectAttempt = 0;
                return;
            }
            // UDP 无握手：PLAYING 成功即可，不做 500ms bus 稳定性等待
            if (udp)
            {
                if (stop.stop_requested())
                {
                    CloseInternal(50 * GST_MSECOND);
                    m_clearImage = true;
                    m_state.store(StreamState::Idle, std::memory_order_release);
                    m_connectAttempt = 0;
                    isStreaming = false;
                    return;
                }
                m_state.store(StreamState::Connected, std::memory_order_release);
                isStreaming = true;
                m_wasStreaming = true;
                m_connectAttempt = 0;
                return;
            }

            // Open() 返回 true 后再观察 500ms，确认 RTP 通道没有延迟报错
            GstBus* bus = nullptr;
            {
                std::lock_guard<std::mutex> lock(m_pipeMutex);
                if (!m_pipeline) ok = false;
                else bus = gst_pipeline_get_bus(GST_PIPELINE(m_pipeline));
            }
            if (ok)
            {
                GstClockTime deadline = gst_clock_get_time(gst_system_clock_obtain()) + 500 * GST_MSECOND;
                GstMessage* errMsg = nullptr;
                while (!stop.stop_requested())
                {
                    const GstClockTime remain = deadline - gst_clock_get_time(gst_system_clock_obtain());
                    if (remain <= 0)
                        break;
                    const GstClockTime slice = remain > 50 * GST_MSECOND ? 50 * GST_MSECOND : remain;
                    errMsg = gst_bus_timed_pop_filtered(bus, slice,
                        (GstMessageType)(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
                    if (errMsg)
                        break;
                }
                gst_object_unref(bus);

                if (errMsg)
                {
                    if (GST_MESSAGE_TYPE(errMsg) == GST_MESSAGE_ERROR)
                    {
                        GError* gerr = nullptr;
                        gst_message_parse_error(errMsg, &gerr, nullptr);
                        SetError(gerr ? gerr->message : "Unknown error");
                        if (gerr) g_error_free(gerr);
                    }
                    else
                    {
                        SetError("End of stream during connect");
                    }
                    gst_message_unref(errMsg);
                    WL_ERROR_TAG("LIVESTREAM", "  Attempt {} stability check FAILED: {}",
                        attempt, GetLastErrorMsg());
                    CloseInternal(100 * GST_MSECOND);
                    m_clearImage = true;
                    ok = false;
                }
            }

            if (stop.stop_requested())
            {
                CloseInternal(50 * GST_MSECOND);
                m_clearImage = true;
                m_state.store(StreamState::Idle, std::memory_order_release);
                m_connectAttempt = 0;
                isStreaming = false;
                return;
            }

            if (ok)
            {
                // 至少展示 300ms 的 Connecting，避免一闪而过
                auto elapsed = std::chrono::steady_clock::now() - m_connectingStart;
                while (elapsed < std::chrono::milliseconds(300) && !stop.stop_requested())
                {
                    std::this_thread::sleep_for(std::chrono::milliseconds(50));
                    elapsed = std::chrono::steady_clock::now() - m_connectingStart;
                }
                if (stop.stop_requested())
                {
                    CloseInternal(50 * GST_MSECOND);
                    m_clearImage = true;
                    m_state.store(StreamState::Idle, std::memory_order_release);
                    m_connectAttempt = 0;
                    isStreaming = false;
                    return;
                }

                WL_INFO_TAG("LIVESTREAM", "  Attempt {} of {} OK", attempt, attempts);
                m_state.store(StreamState::Connected, std::memory_order_release);
                isStreaming = true;
                m_wasStreaming = true;
                m_connectAttempt = 0;
                return;
            }
        }

        const std::string errText = GetLastErrorMsg();
        WL_ERROR_TAG("LIVESTREAM", "  Attempt {} of {} FAILED: {}", attempt, attempts,
            errText.empty() ? "no response" : errText);

        if (attempt < attempts)
        {
            for (int elapsed = 0; elapsed < intervalMs; elapsed += 50)
            {
                if (stop.stop_requested())
                    break;
                std::this_thread::sleep_for(std::chrono::milliseconds(50));
            }
        }
    }

    if (stop.stop_requested())
    {
        m_state.store(StreamState::Idle, std::memory_order_release);
        m_connectAttempt = 0;
        isStreaming = false;
        return;
    }

    WL_ERROR_TAG("LIVESTREAM", "All {} attempts failed.", attempts);
    m_state.store(StreamState::Failed, std::memory_order_release);
    m_connectAttempt = 0;
    m_wasStreaming = false;
    isStreaming = false;
}
GstFlowReturn LiveStream::OnNewSample(GstAppSink* sink, gpointer user_data) {
    auto self = static_cast<LiveStream*>(user_data);
    GstSample* sample = gst_app_sink_pull_sample(sink);
    if (!sample) return GST_FLOW_OK;
    self->m_sampleSeen = true;
    //
    GstCaps* caps = gst_sample_get_caps(sample);
    if (!caps) { gst_sample_unref(sample); return GST_FLOW_OK; }
    GstStructure* s = gst_caps_get_structure(caps, 0);
    int width = 0, height = 0;
    if (s) {
        gst_structure_get_int(s, "width", &width);
        gst_structure_get_int(s, "height", &height);
    }
    //
    GstBuffer* buffer = gst_sample_get_buffer(sample);
    if (!buffer) { gst_sample_unref(sample); return GST_FLOW_OK; }
    GstMapInfo map;
    if (gst_buffer_map(buffer, &map, GST_MAP_READ)) {
        //
        std::vector<uint8_t> tmp(map.size);
        memcpy(tmp.data(), map.data, map.size);
        gst_buffer_unmap(buffer, &map);
        //
        std::lock_guard<std::mutex> lock(self->m_mutex);
        self->m_width = width;
        self->m_height = height;
        self->m_pixels = std::move(tmp); //
        self->m_hasNewFrame = true;
    }
    gst_sample_unref(sample);
    return GST_FLOW_OK;
}
void LiveStream::Close(bool manual) {
    if (manual)
        m_wasStreaming = false;
    m_state.store(StreamState::Closing, std::memory_order_release);
    // 先取消并 join 连接线程，再拆管线；锁外的 join 不会和 UI 争 m_pipeMutex。
    StopConnectThread();
    CloseInternal(100 * GST_MSECOND);
    m_clearImage = true;
    // 连接线程可能刚好在 request_stop 前成功并把状态写成 Connected；
    // Close 是最终决定，统一落回 Idle。
    m_state.store(StreamState::Idle, std::memory_order_release);
}
void LiveStream::CancelConnect() {
    StopConnectThread();
    m_connectAttempt = 0;
    isStreaming = false;
    if (State() == StreamState::Connecting)
        m_state.store(StreamState::Idle, std::memory_order_release);
}
void LiveStream::StopAutoReconnect() {
    // 用户主动断开：不仅要停重连标志，还必须关闭当前 pipeline
    Close(true);
}
void LiveStream::CloseInternal(GstClockTime timeout) {
    isStreaming = false;
    std::lock_guard<std::mutex> lock(m_pipeMutex);
    if (m_pipeline) {
        // 先发信号让 pipeline 停止接收新 buffer
        GstElement* sink = gst_bin_get_by_name(GST_BIN(m_pipeline), "mysink");
        if (sink) {
            g_signal_handlers_disconnect_by_data(sink, this);
            gst_object_unref(sink);
        }
        // 设置 NULL 状态，有超时保护
        gst_element_set_state(m_pipeline, GST_STATE_NULL);
        GstState state, pending;
        gst_element_get_state(m_pipeline, &state, &pending, timeout);
        gst_object_unref(m_pipeline);
        m_pipeline = nullptr;
    }
    // m_image 由 UI 线程在 Update() 里统一释放，避免后台线程 reset 与 UI 绘制竞争
    m_clearImage = true;
}
void LiveStream::Update() {
    // 后台线程可能已经拆了管线；纹理只在 UI 线程释放
    if (m_clearImage.exchange(false)) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_image.reset();
    }
    if (RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Preview)
    {
        if (!m_image)
        {
            static std::shared_ptr<Walnut::Image> icon = [] { runtime::ImageVideoSource src("asset/picture/Kernel.png"); return src.Image(); }();
            if (icon)
            {
                m_image = icon;
                m_width = 1280; m_height = 720;
                m_state.store(StreamState::Connected, std::memory_order_release);
                isStreaming.store(true, std::memory_order_release);
                m_currentFPS = 30;
                m_previewActive = true;
                m_wasStreaming.store(false, std::memory_order_release);
            }
        }
        return;
    }
    if (m_previewActive)
    {
        m_previewActive = false;
        m_image.reset();
        isStreaming.store(false, std::memory_order_release);
        m_state.store(StreamState::Idle, std::memory_order_release);
        m_width = m_height = 0;
        m_currentFPS = 0;
    }
    const StreamState state = State();
    if (state == StreamState::Connecting || state == StreamState::Closing)
        return;
    // UDP: 无连接协议，不做任何错误检测，只管收帧
    if (protocol != TransportProto::UDP) {
        GstBus* bus = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_pipeMutex);
            if (!m_pipeline) return;
            bus = gst_pipeline_get_bus(GST_PIPELINE(m_pipeline));
        }
        GstMessage* msg = gst_bus_pop_filtered(bus,
            (GstMessageType)(GST_MESSAGE_ERROR | GST_MESSAGE_EOS));
        if (msg) {
            if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_ERROR) {
                GError* err = nullptr;
                gchar* debug = nullptr;
                gst_message_parse_error(msg, &err, &debug);
                WL_ERROR_TAG("LIVESTREAM", "Runtime error: {} (debug: {})",
                    err ? err->message : "unknown", debug ? debug : "none");
                SetError(err ? err->message : "Unknown error");
                if (err) g_error_free(err);
                if (debug) g_free(debug);
                gst_message_unref(msg);
                isStreaming = false;
                m_hasError = true;
            }
            else if (GST_MESSAGE_TYPE(msg) == GST_MESSAGE_EOS) {
                WL_INFO_TAG("LIVESTREAM", "End of stream");
                gst_message_unref(msg);
                isStreaming = false;
                m_hasError = true;
            }
            else {
                gst_message_unref(msg);
            }
        }
        gst_object_unref(bus);
        // 运行时错误：UI 线程直接进入 Closing（内部有 100ms 超时），
        // 不再 detach 一个 Close 线程，避免对象析构后线程继续访问 this。
        if (m_hasError.exchange(false)) {
            m_state.store(StreamState::Closing, std::memory_order_release);
            Close(false);
            return;
        }
    }
    if (State() != StreamState::Connected)
        return;
    // 下面继续帧采集（UDP / TCP 共用）
    int w, h;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_hasNewFrame || m_pixels.empty()) return;
        m_localBuffer.swap(m_pixels); //
        w = m_width;
        h = m_height;
        m_hasNewFrame = false;
    }
    if (w <= 0 || h <= 0) return;
    //
    if (!m_image || m_image->GetWidth() != w || m_image->GetHeight() != h) {
        m_image = std::make_shared<Walnut::Image>(w, h, Walnut::ImageFormat::RGBA);
    }
    //  GPU  (Walnut )
    auto uploadStart = std::chrono::high_resolution_clock::now();
    m_image->SetData(m_localBuffer.data());
    auto uploadEnd = std::chrono::high_resolution_clock::now();
    //
    double uploadMs = std::chrono::duration<double, std::milli>(uploadEnd - uploadStart).count();
    if (uploadMs > 5.0) {
        // OutputDebugStringA  Windows
    }
    //  FPS
    m_frameCount++;
    auto now = std::chrono::high_resolution_clock::now();
    double time = std::chrono::duration<double>(now.time_since_epoch()).count();
    if (time - m_lastFpsTime >= 1.0) {
        m_currentFPS = m_frameCount;
        m_frameCount = 0;
        m_lastFpsTime = time;
    }
}


