// ============================================================================
// File   : Robot-UI/src/model/ProtocolStream.h
// Module : Model / Protocol
// Brief  : 声明 FrameStreamStats 统计结构与 FrameStream 流定界类接口
// Details:
//   - 定义 FrameStreamStats 记录输入字节数、成功帧数、拒绝次数及丢弃字节数
//   - 声明 FrameStream 提供 Push、Peek、Accept、Reject、DropRemainder 与 Reset 接口
//   - 内部以 Spec 存储候选帧模板锚点及偏移，并维护扫描游标与候选帧状态字段
// ============================================================================
#pragma once

#include "model/ProtocolModel.h"

#include <cstddef>
#include <cstdint>
#include <string>
#include <vector>

namespace proto
{
    // ----------------------------------------------------------------------------
    // 流式拆帧统计与状态
    // ----------------------------------------------------------------------------
    // 记录字节流接收、成功组帧、拒绝校验及丢弃字节的累计统计
    struct FrameStreamStats
    {
        uint64_t bytesIn = 0;
        uint64_t frames = 0;
        uint64_t rejects = 0;
        uint64_t droppedBytes = 0;
    };

    // ----------------------------------------------------------------------------
    // 基于锚点的流式拆帧器
    // ----------------------------------------------------------------------------
    // 在连续字节流或分包数据中按固定字段锚点定位并切分候选协议帧
    class FrameStream
    {
    public:
        // 根据启用帧列表预提取固定锚点并构造流式拆帧器，packetized 指示是否为分包传输
        FrameStream(const Model& model, const std::vector<Frame>& frames, bool packetized);

        bool Valid() const { return m_Error.empty() && !m_Specs.empty(); }
        const std::string& Error() const { return m_Error; }

        // 将新到达的原始字节追加到内部缓冲区并在超限时触发溢出裁剪
        void Push(const uint8_t* data, size_t size);

        // 扫描缓冲区查找最早匹配的候选帧，返回帧定义及只读字节切片
        bool Peek(Frame& frame, const uint8_t*& bytes, size_t& length);

        // 确认当前候选帧有效，将其连同前置垃圾字节从缓冲区移除
        void Accept();
        // 拒绝当前候选帧并推进扫描游标以尝试后续或同位置其他帧规格
        void Reject();

        // 在分包模式下清空本包剩余未消费字节并计入丢弃统计
        void DropRemainder();

        // 清空内部接收缓冲区并重置扫描游标与候选帧状态
        void Reset();

        const FrameStreamStats& Stats() const { return m_Stats; }

    private:

        // ----------------------------------------------------------------------------
        // 内部锚点规格与缓冲区状态
        // ----------------------------------------------------------------------------
        // 缓存单个启用帧的连续固定字节锚点、偏移及期望总帧长
        struct Spec
        {
            Frame                frame;
            std::vector<uint8_t> anchor;
            size_t               anchorOffset = 0;
            size_t               total = 0;
        };

        // 未找到锚点时仅保留末尾可能跨包截断的字节并丢弃其余旧数据
        void TrimWithoutAnchor();
        // 缓冲区超出上限时丢弃前半段旧数据以防止内存无限增长
        void TrimOverflow();

        const Model*        m_Model = nullptr;
        std::vector<Spec>   m_Specs;
        std::vector<uint8_t> m_Buf;
        size_t              m_ScanPos = 0;
        size_t              m_ScanSpecStart = 0;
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
}
