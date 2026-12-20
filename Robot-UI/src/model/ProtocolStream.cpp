// ============================================================================
// File   : Robot-UI/src/model/ProtocolStream.cpp
// Module : Model / Protocol
// Brief  : 实现 FrameStream 基于固定锚点扫描的字节流帧定界与缓冲管理
// Details:
//   - FrameStream 构造函数编码启用帧模板，提取连续 Fixed 字段作为同步锚点与偏移
//   - Push 与 TrimOverflow/TrimWithoutAnchor 维护缓冲区上限并统计丢弃字节
//   - Peek 在缓冲区搜索最早匹配锚点定位候选帧，配合 Accept/Reject/Reset 消费
// ============================================================================
#include "model/ProtocolStream.h"

#include <algorithm>
#include <limits>

namespace proto
{
    namespace
    {
        constexpr size_t kNone = (size_t)-1;
        constexpr size_t kMaxBuffer = 64 * 1024;
    }

    // ----------------------------------------------------------------------------
    // 初始化与锚点提取
    // ----------------------------------------------------------------------------
    // 遍历启用帧生成模板字节并提取首个连续 Fixed 字段序列作为同步锚点
    FrameStream::FrameStream(const Model& model, const std::vector<Frame>& frames, bool packetized)
        : m_Model(&model), m_Packetized(packetized)
    {
        for (const Frame& f : frames)
        {
            if (!f.enabled)
                continue;

            const int total = Model::FrameSize(f);
            if (total <= 0)
            {
                if (m_Error.empty())
                    m_Error = "帧 " + f.name + " 的帧长为 0";
                continue;
            }

            // 通过空值编码生成帧模板，用于提取 Fixed 字段的实际字节模式
            std::vector<uint8_t> tmpl;
            if (!model.Encode(f, {}, tmpl) || tmpl.size() < (size_t)total)
            {
                if (m_Error.empty())
                    m_Error = "帧 " + f.name + " 无法生成模板";
                continue;
            }

            int first = -1;
            for (int i = 0; i < (int)f.fields.size(); ++i)
            {
                const FieldRow& r = f.fields[i];
                if (r.source == FieldSource::Fixed && Model::RowSize(r) > 0)
                {
                    first = i;
                    break;
                }
            }
            if (first < 0)
            {
                if (m_Error.empty())
                    m_Error = "帧 " + f.name + " 没有 fixed 字段，无法在字节流上定位（仅 UDP 可用）";
                continue;
            }

            // 合并从首个 Fixed 字段起的连续 Fixed 字段以最大化锚点区分度
            size_t offset = (size_t)Model::RowOffset(f, first);
            size_t end = offset + (size_t)Model::RowSize(f.fields[first]);
            for (int i = first + 1; i < (int)f.fields.size(); ++i)
            {
                const FieldRow& r = f.fields[i];
                if (r.source != FieldSource::Fixed)
                    break;
                if ((size_t)Model::RowOffset(f, i) != end)
                    break;
                end += (size_t)Model::RowSize(r);
            }
            if (end > tmpl.size() || end <= offset)
            {
                if (m_Error.empty())
                    m_Error = "帧 " + f.name + " 的锚点越界";
                continue;
            }

            Spec spec;
            spec.frame = f;
            spec.anchor.assign(tmpl.begin() + (std::ptrdiff_t)offset,
                tmpl.begin() + (std::ptrdiff_t)end);
            spec.anchorOffset = offset;
            spec.total = (size_t)total;
            m_MaxAnchor = std::max(m_MaxAnchor, spec.anchor.size());
            m_Specs.push_back(std::move(spec));
        }

        if (m_Specs.empty() && m_Error.empty())
            m_Error = "没有可用的接收帧定义";
    }

    // ----------------------------------------------------------------------------
    // 数据写入与帧扫描
    // ----------------------------------------------------------------------------
    // 追加输入字节到缓冲区并在超过两倍阈值时触发溢出裁剪
    void FrameStream::Push(const uint8_t* data, size_t size)
    {
        if (!data || size == 0)
            return;
        m_Stats.bytesIn += size;
        m_Buf.insert(m_Buf.end(), data, data + size);
        if (m_Buf.size() > kMaxBuffer * 2)
            TrimOverflow();
    }

    // 在缓冲区中搜索最靠前的帧锚点并输出完整候选帧切片
    bool FrameStream::Peek(Frame& frame, const uint8_t*& bytes, size_t& length)
    {
        m_HasCandidate = false;
        if (m_Specs.empty() || m_Buf.empty())
            return false;
        if (m_ScanPos > m_Buf.size())
            m_ScanPos = m_Buf.size();

        // 限制单次扫描迭代上限，防止异常帧规格或高频短锚点导致死循环
        for (int guard = 0; guard < 4096; ++guard)
        {
            size_t bestPos = kNone;
            size_t bestSpec = 0;
            for (size_t si = 0; si < m_Specs.size(); ++si)
            {
                const Spec& sp = m_Specs[si];
                // 同位置被拒绝后跳过索引不大于上次候选的规格，避免重复匹配同一锚点
                const size_t searchFrom = (si < m_ScanSpecStart) ? (m_ScanPos + 1) : m_ScanPos;
                if (searchFrom >= m_Buf.size())
                    continue;
                auto it = std::search(m_Buf.begin() + (std::ptrdiff_t)searchFrom,
                    m_Buf.end(), sp.anchor.begin(), sp.anchor.end());
                if (it == m_Buf.end())
                    continue;
                const size_t pos = (size_t)(it - m_Buf.begin());
                if (pos < bestPos)
                {
                    bestPos = pos;
                    bestSpec = si;
                }
            }

            if (bestPos == kNone)
            {
                TrimWithoutAnchor();
                return false;
            }

            const Spec& sp = m_Specs[bestSpec];
            // 锚点前字节不足以容纳帧头前置字段，跳过该误匹配并推进扫描起点
            if (bestPos < sp.anchorOffset)
            {
                if (bestSpec + 1 < m_Specs.size())
                {
                    m_ScanPos = bestPos;
                    m_ScanSpecStart = bestSpec + 1;
                }
                else
                {
                    m_ScanPos = bestPos + 1;
                    m_ScanSpecStart = 0;
                }
                continue;
            }

            const size_t start = bestPos - sp.anchorOffset;
            // 已命中完整锚点但帧尾尚未到达，挂起等待后续数据并防溢出
            if (m_Buf.size() < start + sp.total)
            {
                m_ScanPos = bestPos;
                m_ScanSpecStart = bestSpec;
                TrimOverflow();
                return false;
            }

            m_HasCandidate = true;
            m_CandSpec = bestSpec;
            m_CandPos = bestPos;
            m_CandStart = start;
            m_CandLen = sp.total;
            frame = sp.frame;
            bytes = m_Buf.data() + start;
            length = sp.total;
            return true;
        }
        return false;
    }

    // ----------------------------------------------------------------------------
    // 候选帧确认与状态重置
    // ----------------------------------------------------------------------------
    // 消费当前候选帧及前置无效字节并重置扫描游标
    void FrameStream::Accept()
    {
        if (!m_HasCandidate)
            return;
        const size_t end = m_CandStart + m_CandLen;
        if (m_CandStart > 0)
            m_Stats.droppedBytes += m_CandStart;
        m_Buf.erase(m_Buf.begin(), m_Buf.begin() + (std::ptrdiff_t)end);
        m_ScanPos = 0;
        m_ScanSpecStart = 0;
        m_HasCandidate = false;
        m_Stats.frames += 1;
    }

    // 拒绝当前候选帧并推进规格索引或字节游标继续后续匹配
    void FrameStream::Reject()
    {
        if (!m_HasCandidate)
            return;
        if (m_CandSpec + 1 < m_Specs.size())
        {
            m_ScanPos = m_CandPos;
            m_ScanSpecStart = m_CandSpec + 1;
        }
        else
        {
            m_ScanPos = m_CandPos + 1;
            m_ScanSpecStart = 0;
        }
        m_HasCandidate = false;
        m_Stats.rejects += 1;
        // 游标已越过当前缓冲区末尾时立即裁剪无效前缀避免重复扫描
        if (m_ScanPos >= m_Buf.size())
            TrimWithoutAnchor();
    }

    // 仅在分包模式下丢弃当前数据包尾部残留字节并记录统计
    void FrameStream::DropRemainder()
    {
        if (!m_Packetized)
            return;
        if (!m_Buf.empty())
            m_Stats.droppedBytes += m_Buf.size();
        m_Buf.clear();
        m_ScanPos = 0;
        m_ScanSpecStart = 0;
        m_HasCandidate = false;
    }

    // 清空缓冲区并复位扫描游标和候选帧状态以重同步字节流
    void FrameStream::Reset()
    {
        m_Buf.clear();
        m_ScanPos = 0;
        m_ScanSpecStart = 0;
        m_HasCandidate = false;
    }

    // ----------------------------------------------------------------------------
    // 缓冲区裁剪与防溢出
    // ----------------------------------------------------------------------------
    // 未命中锚点时截断缓冲区旧数据，仅保留可能构成跨包锚点的尾部字节
    void FrameStream::TrimWithoutAnchor()
    {
        // 保留 m_MaxAnchor - 1 字节以衔接下一批数据中可能被拆分的锚点前缀
        const size_t keep = (m_MaxAnchor > 0) ? (m_MaxAnchor - 1) : 0;
        if (m_Buf.size() > keep)
        {
            const size_t drop = m_Buf.size() - keep;
            m_Stats.droppedBytes += drop;
            m_Buf.erase(m_Buf.begin(), m_Buf.begin() + (std::ptrdiff_t)drop);
        }
        m_ScanPos = 0;
        m_ScanSpecStart = 0;
    }

    // 缓冲区超过 kMaxBuffer 时强制丢弃前半段旧数据防止内存膨胀
    void FrameStream::TrimOverflow()
    {
        if (m_Buf.size() <= kMaxBuffer)
            return;
        // 回退保留半个 kMaxBuffer 窗口，同时清零扫描状态以保证游标有效
        const size_t drop = m_Buf.size() - kMaxBuffer / 2;
        m_Stats.droppedBytes += drop;
        m_Buf.erase(m_Buf.begin(), m_Buf.begin() + (std::ptrdiff_t)drop);
        m_ScanPos = 0;
        m_ScanSpecStart = 0;
        m_HasCandidate = false;
    }
}
