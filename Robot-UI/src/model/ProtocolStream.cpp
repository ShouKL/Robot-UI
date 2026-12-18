// ==========================================================================
// ProtocolStream.cpp — 按 .protocol 帧定义做流式切帧（不含 CRC 实现）
// ==========================================================================
#include "ProtocolStream.h"

#include <algorithm>
#include <limits>

namespace proto
{
    namespace
    {
        constexpr size_t kNone = (size_t)-1;
        constexpr size_t kMaxBuffer = 64 * 1024;
    }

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

            // 用 Encode 生成一份“模板帧”，锚点字节直接从这里取，
            // 避免在切帧器里再写一套字段编码（单一真相）。
            std::vector<uint8_t> tmpl;
            if (!model.Encode(f, {}, tmpl) || tmpl.size() < (size_t)total)
            {
                if (m_Error.empty())
                    m_Error = "帧 " + f.name + " 无法生成模板";
                continue;
            }

            // 第一段连续的 fixed 字段 = 锚点（用户把任何常量字段放哪都行）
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

    void FrameStream::Push(const uint8_t* data, size_t size)
    {
        if (!data || size == 0)
            return;
        m_Stats.bytesIn += size;
        m_Buf.insert(m_Buf.end(), data, data + size);
        if (m_Buf.size() > kMaxBuffer * 2)
            TrimOverflow();
    }

    bool FrameStream::Peek(Frame& frame, const uint8_t*& bytes, size_t& length)
    {
        m_HasCandidate = false;
        if (m_Specs.empty() || m_Buf.empty())
            return false;
        if (m_ScanPos > m_Buf.size())
            m_ScanPos = m_Buf.size();

        // 循环处理“锚点太靠前 / 帧长不够 / 假锚点”等情况
        for (int guard = 0; guard < 4096; ++guard)
        {
            size_t bestPos = kNone;
            size_t bestSpec = 0;
            for (size_t si = 0; si < m_Specs.size(); ++si)
            {
                const Spec& sp = m_Specs[si];
                auto it = std::search(m_Buf.begin() + (std::ptrdiff_t)m_ScanPos,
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
            if (bestPos < sp.anchorOffset)
            {
                m_ScanPos = bestPos + 1;
                continue;
            }

            const size_t start = bestPos - sp.anchorOffset;
            if (m_Buf.size() < start + sp.total)
            {
                // 锚点在，但整帧还没到：保留，等下一次 Push
                m_ScanPos = bestPos;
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

    void FrameStream::Accept()
    {
        if (!m_HasCandidate)
            return;
        const size_t end = m_CandStart + m_CandLen;
        if (m_CandStart > 0)
            m_Stats.droppedBytes += m_CandStart;
        m_Buf.erase(m_Buf.begin(), m_Buf.begin() + (std::ptrdiff_t)end);
        m_ScanPos = 0;
        m_HasCandidate = false;
        m_Stats.frames += 1;
    }

    void FrameStream::Reject()
    {
        if (!m_HasCandidate)
            return;
        // 假锚点/坏帧：从锚点后 1 字节继续找，不能整块丢
        m_ScanPos = m_CandPos + 1;
        m_HasCandidate = false;
        m_Stats.rejects += 1;
        if (m_ScanPos >= m_Buf.size())
            TrimWithoutAnchor();
    }

    void FrameStream::DropRemainder()
    {
        if (!m_Packetized)
            return;
        if (!m_Buf.empty())
            m_Stats.droppedBytes += m_Buf.size();
        m_Buf.clear();
        m_ScanPos = 0;
        m_HasCandidate = false;
    }

    void FrameStream::Reset()
    {
        m_Buf.clear();
        m_ScanPos = 0;
        m_HasCandidate = false;
    }

    void FrameStream::TrimWithoutAnchor()
    {
        // 没有任何锚点：只保留“可能是锚点前半段”的尾巴
        const size_t keep = (m_MaxAnchor > 0) ? (m_MaxAnchor - 1) : 0;
        if (m_Buf.size() > keep)
        {
            const size_t drop = m_Buf.size() - keep;
            m_Stats.droppedBytes += drop;
            m_Buf.erase(m_Buf.begin(), m_Buf.begin() + (std::ptrdiff_t)drop);
        }
        m_ScanPos = 0;
    }

    void FrameStream::TrimOverflow()
    {
        if (m_Buf.size() <= kMaxBuffer)
            return;
        const size_t drop = m_Buf.size() - kMaxBuffer / 2;
        m_Stats.droppedBytes += drop;
        m_Buf.erase(m_Buf.begin(), m_Buf.begin() + (std::ptrdiff_t)drop);
        m_ScanPos = 0;
        m_HasCandidate = false;
    }
} // namespace proto
