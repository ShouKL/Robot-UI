#pragma once
// ==========================================================================
// ProtocolStream.h — 协议侧的流式切帧器
// --------------------------------------------------------------------------
// 传输层只负责送字节；这里按 .protocol 的帧定义把字节流切成帧：
//   · 锚点 = 帧内第一段连续的 source: fixed 字段（不是特判 header/tail）
//   · 帧长 = Model::FrameSize（所有字段定宽，静态）
//   · 对错 = Model::Decode（CRC / 固定字段 / 长度），这里不算 CRC
// 支持：
//   · 跨 read 保留未消费字节（TCP / USB 串口）
//   · packetized：一包一块，包尾半帧丢弃（UDP）
//   · 坏锚点/坏帧跳 1 字节重扫，不整块丢
// ==========================================================================
#include "Protocol.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace proto
{
    struct FrameStreamStats
    {
        uint64_t bytesIn = 0;      // Push 进来的总字节
        uint64_t frames = 0;       // Accept 的帧数
        uint64_t rejects = 0;      // 假锚点/坏帧次数
        uint64_t droppedBytes = 0; // 重同步时丢弃的字节
    };

    class FrameStream
    {
    public:
        // frames 一般传 rx 帧列表；packetized=true 用于 UDP（包边界即丢弃点）
        FrameStream(const Model& model, const std::vector<Frame>& frames, bool packetized);

        bool Valid() const { return m_Error.empty() && !m_Specs.empty(); }
        const std::string& Error() const { return m_Error; }

        // 追加字节（传输层读到多少就喂多少）
        void Push(const uint8_t* data, size_t size);

        // 找一个候选帧；返回 false 表示“还没凑够一帧/当前没有锚点”
        // 成功时 bytes 指向内部缓冲，调用方必须先 Decode，再 Accept/Reject。
        bool Peek(Frame& frame, const uint8_t*& bytes, size_t& length);

        // Decode 成功：消费当前候选帧及其前面的垃圾字节
        void Accept();
        // Decode 失败：跳过锚点 1 字节，继续找
        void Reject();

        // packetized 模式：一次数据报处理完后丢弃包尾残余
        void DropRemainder();

        // 连接/断开时清空缓冲（统计保留）
        void Reset();

        const FrameStreamStats& Stats() const { return m_Stats; }

    private:
        struct Spec
        {
            Frame                frame;
            std::vector<uint8_t> anchor;
            size_t               anchorOffset = 0;
            size_t               total = 0;
        };

        void TrimWithoutAnchor();
        void TrimOverflow();

        const Model*        m_Model = nullptr;
        std::vector<Spec>   m_Specs;
        std::vector<uint8_t> m_Buf;
        size_t              m_ScanPos = 0;
        size_t              m_MaxAnchor = 0;
        bool                m_Packetized = false;
        std::string         m_Error;
        FrameStreamStats    m_Stats;

        bool   m_HasCandidate = false;
        size_t m_CandSpec = 0;
        size_t m_CandPos = 0;
        size_t m_CandStart = 0;
        size_t m_CandLen = 0;
    };
} // namespace proto
