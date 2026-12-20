// ============================================================================
// File   : Robot-UI/src/runtime/video/StreamRuntime.cpp
// Module : Runtime / Video
// Brief  : 实现 LiveStream 的 GStreamer 拉流管线启停、重连与帧纹理上传
// Details:
//   - Open 与 CloseInternal 维护 m_pipeline 生命周期及 mysink 回调
//   - TryOpen 与 ConnectLoop 基于协议和 stop_token 执行连接重试
//   - Update 将像素缓冲上传至 Walnut::Image 并按秒统计 m_currentFPS
// ============================================================================
#include "model/StreamModel.h"
#include "runtime/bus/RuntimeMode.h"
#include "runtime/bus/RuntimeBackends.h"

#include "Walnut/Image.h"
#include "../../../../Walnut/vendor/stb_image/stb_image.h"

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

// ----------------------------------------------------------------------------
// 管线构建与连接建立
// ----------------------------------------------------------------------------
// 构建并启动 GStreamer 管线，等待进入 PLAYING 状态或收到首帧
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
        std::lock_guard<std::mutex> lock(m_pipeMutex);
        if (m_pipeline) {
            gst_object_unref(m_pipeline);
            m_pipeline = nullptr;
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

    // 清理管线前先解绑回调信号并切至 NULL 状态，防止析构期间触发采样回调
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

    {
        // 持锁增加引用计数后立即解锁再阻塞等待状态切换，避免阻塞期间持锁死锁
        GstElement* pipeRef = nullptr;
        {
            std::lock_guard<std::mutex> lock(m_pipeMutex);
            if (m_pipeline)
                pipeRef = static_cast<GstElement*>(gst_object_ref(m_pipeline));
        }
        if (pipeRef) {
            GstState reached = GST_STATE_VOID_PENDING, pending = GST_STATE_VOID_PENDING;
            const GstStateChangeReturn waitRet = gst_element_get_state(
                pipeRef, &reached, &pending, 200 * GST_MSECOND);
            gst_object_unref(pipeRef);
            if (waitRet == GST_STATE_CHANGE_SUCCESS && reached == GST_STATE_PLAYING) {
                gst_object_unref(bus);
                return true;
            }
        }
    }

    const auto deadline = std::chrono::steady_clock::now() + std::chrono::seconds(5);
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

        if (std::chrono::steady_clock::now() >= deadline)
            break;

        // 以 50ms 短超时轮询总线消息，兼顾及时响应取消请求与首帧到达标志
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
            {
                std::lock_guard<std::mutex> lock(m_pipeMutex);
                if (m_pipeline)
                    gst_element_get_state(m_pipeline, &asyncState, &asyncPending, 0);
            }
            gst_message_unref(msg);
            if (asyncState == GST_STATE_PLAYING) {
                gst_object_unref(bus);
                return true;
            }
            continue;
        }
        // 仅当状态变更消息源自顶层管线本身时才判定连接就绪，忽略子元件状态变化
        if (type == GST_MESSAGE_STATE_CHANGED) {
            bool isPipeSrc = false;
            {
                std::lock_guard<std::mutex> lock(m_pipeMutex);
                isPipeSrc = (m_pipeline && GST_MESSAGE_SRC(msg) == GST_OBJECT(m_pipeline));
            }
            if (isPipeSrc) {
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

// ----------------------------------------------------------------------------
// 异步重连调度与循环
// ----------------------------------------------------------------------------
// 启动后台重连线程发起 RTSP 连接，若已在连接、已连接或关闭中则直接忽略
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
// 在工作线程中按重试次数循环执行连接，并在成功时进行短暂稳定性校验
void LiveStream::ConnectLoop(std::stop_token stop, int totalAttempts, int intervalMs)
{
    // UDP 模式无连接握手过程，强制将最大尝试次数限制为 1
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
            if (m_sampleSeen.load())
            {
                WL_INFO_TAG("LIVESTREAM", "  Attempt {} of {} OK (first frame)", attempt, attempts);
                m_state.store(StreamState::Connected, std::memory_order_release);
                isStreaming = true;
                m_wasStreaming = true;
                m_connectAttempt = 0;
                return;
            }
            // UDP 模式下不等待首帧与总线稳定性检查，打开管线后即标记为已连接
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

            GstBus* bus = nullptr;
            {
                std::lock_guard<std::mutex> lock(m_pipeMutex);
                if (!m_pipeline) ok = false;
                else bus = gst_pipeline_get_bus(GST_PIPELINE(m_pipeline));
            }
            if (ok)
            {
                // 非 UDP 模式下若尚未收到首帧，则在 500ms 窗口内监听错误或 EOS 以确认稳定
                const auto deadline = std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
                GstMessage* errMsg = nullptr;
                while (!stop.stop_requested())
                {
                    const auto now = std::chrono::steady_clock::now();
                    if (now >= deadline)
                        break;
                    const auto remainMs = std::chrono::duration_cast<std::chrono::milliseconds>(deadline - now).count();
                    const GstClockTime slice = (GstClockTime)(remainMs > 50 ? 50 : (remainMs > 0 ? remainMs : 1)) * GST_MSECOND;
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
                // 保证从发起连接到切为已连接状态至少间隔 300ms，期间按 50ms 分片响应停止请求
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

// ----------------------------------------------------------------------------
// 媒体帧采样回调处理
// ----------------------------------------------------------------------------
// GStreamer appsink 新帧回调，提取 RGBA 像素数据并写入缓冲供渲染线程消费
GstFlowReturn LiveStream::OnNewSample(GstAppSink* sink, gpointer user_data) {
    auto self = static_cast<LiveStream*>(user_data);
    GstSample* sample = gst_app_sink_pull_sample(sink);
    if (!sample) return GST_FLOW_OK;
    self->m_sampleSeen = true;
    GstCaps* caps = gst_sample_get_caps(sample);
    if (!caps) { gst_sample_unref(sample); return GST_FLOW_OK; }
    GstStructure* s = gst_caps_get_structure(caps, 0);
    int width = 0, height = 0;
    if (s) {
        gst_structure_get_int(s, "width", &width);
        gst_structure_get_int(s, "height", &height);
    }
    GstBuffer* buffer = gst_sample_get_buffer(sample);
    if (!buffer) { gst_sample_unref(sample); return GST_FLOW_OK; }
    GstMapInfo map;
    if (width > 0 && height > 0 && gst_buffer_map(buffer, &map, GST_MAP_READ)) {
        const size_t need = (size_t)width * (size_t)height * 4;
        if (map.size >= need) {
            // 先在锁外完成像素拷贝与解映射，再加锁移动赋值，避免阻塞 GStreamer 推流线程
            std::vector<uint8_t> tmp(need);
            memcpy(tmp.data(), map.data, need);
            gst_buffer_unmap(buffer, &map);
            std::lock_guard<std::mutex> lock(self->m_mutex);
            self->m_width = width;
            self->m_height = height;
            self->m_pixels = std::move(tmp);
            self->m_hasNewFrame = true;
        }
        else {
            gst_buffer_unmap(buffer, &map);
        }
    }
    gst_sample_unref(sample);
    return GST_FLOW_OK;
}

// ----------------------------------------------------------------------------
// 连接关闭与资源清理
// ----------------------------------------------------------------------------
// 停止连接线程并销毁视频管线，manual 为真时清除自动重连标记
void LiveStream::Close(bool manual) {
    if (manual)
        m_wasStreaming = false;
    m_state.store(StreamState::Closing, std::memory_order_release);
    StopConnectThread();
    CloseInternal(100 * GST_MSECOND);
    m_clearImage = true;
    m_state.store(StreamState::Idle, std::memory_order_release);
}
// 中止正在进行的后台连接线程，并在处于 Connecting 状态时复位为 Idle
void LiveStream::CancelConnect() {
    StopConnectThread();
    m_connectAttempt = 0;
    isStreaming = false;
    if (State() == StreamState::Connecting)
        m_state.store(StreamState::Idle, std::memory_order_release);
}
void LiveStream::StopAutoReconnect() {
    Close(true);
}
// 持管线锁解绑 appsink 信号并将 GStreamer 管线切换至 NULL 后释放
void LiveStream::CloseInternal(GstClockTime timeout) {
    isStreaming = false;
    std::lock_guard<std::mutex> lock(m_pipeMutex);
    if (m_pipeline) {
        // 必须先断开 new-sample 信号再置为 NULL 并等待状态切换，防止释放后回调竞争
        GstElement* sink = gst_bin_get_by_name(GST_BIN(m_pipeline), "mysink");
        if (sink) {
            g_signal_handlers_disconnect_by_data(sink, this);
            gst_object_unref(sink);
        }
        gst_element_set_state(m_pipeline, GST_STATE_NULL);
        GstState state, pending;
        gst_element_get_state(m_pipeline, &state, &pending, timeout);
        gst_object_unref(m_pipeline);
        m_pipeline = nullptr;
    }
    m_clearImage = true;
}

// ----------------------------------------------------------------------------
// 主线程帧更新与纹理上传
// ----------------------------------------------------------------------------
// 在主线程处理预览占位图、轮询非 UDP 总线错误并将最新视频帧上传至纹理
void LiveStream::Update() {
    // 延迟至主线程安全释放图像纹理对象，避免后台线程直接销毁渲染资源
    if (m_clearImage.exchange(false)) {
        std::lock_guard<std::mutex> lock(m_mutex);
        m_image.reset();
    }
    // 预览模式下加载静态占位图并模拟已连接状态，退出预览时重置状态与分辨率
    if (RuntimeManager::GlobalMode() == (int)RuntimeManager::Mode::Preview)
    {
        if (!m_image)
        {
            runtime::ImageVideoSource src("asset/picture/Kernel.png");
            auto icon = src.Image();
            if (icon)
            {
                m_image = std::move(icon);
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
    if (protocol != TransportProto::UDP) {
        GstBus* bus = nullptr;
        {
            // 仅在管线锁内获取总线引用后立即解锁，避免弹出消息及后续 Close 调用导致死锁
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
        if (m_hasError.exchange(false)) {
            m_state.store(StreamState::Closing, std::memory_order_release);
            Close(false);
            return;
        }
    }
    if (State() != StreamState::Connected)
        return;
    int w, h;
    {
        std::lock_guard<std::mutex> lock(m_mutex);
        if (!m_hasNewFrame || m_pixels.empty()) return;
        // 通过 swap 交换像素缓冲区并立即释放互斥锁，减少锁内拷贝与线程等待
        m_localBuffer.swap(m_pixels);
        w = m_width;
        h = m_height;
        m_hasNewFrame = false;
    }
    if (w <= 0 || h <= 0) return;
    if (m_localBuffer.size() < (size_t)w * (size_t)h * 4) return;
    // 仅当图像尚未创建或分辨率发生变化时重建 Walnut::Image 纹理对象
    if (!m_image || m_image->GetWidth() != w || m_image->GetHeight() != h) {
        m_image = std::make_shared<Walnut::Image>(w, h, Walnut::ImageFormat::RGBA);
    }
    auto uploadStart = std::chrono::high_resolution_clock::now();
    m_image->SetData(m_localBuffer.data());
    auto uploadEnd = std::chrono::high_resolution_clock::now();
    double uploadMs = std::chrono::duration<double, std::milli>(uploadEnd - uploadStart).count();
    if (uploadMs > 5.0) {
    }
    m_frameCount++;
    auto now = std::chrono::high_resolution_clock::now();
    double time = std::chrono::duration<double>(now.time_since_epoch()).count();
    if (time - m_lastFpsTime >= 1.0) {
        m_currentFPS = m_frameCount;
        m_frameCount = 0;
        m_lastFpsTime = time;
    }
}
