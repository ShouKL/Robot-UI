// ============================================================================
// File   : Robot-UI/src/ui/canvas/NodeCanvasModel.h
// Module : UI / Canvas
// Brief  : 声明节点画布模型接口 INodeCanvasModel 及剪贴板粘贴与快捷键辅助函数
// Details:
//   - INodeCanvasModel 定义节点查询、选择、状态快照、坐标读写及剪贴板创建接口
//   - EncodeClipboard、DecodeClipboard 与 PasteNodes 实现 YAML 节点连线粘贴
//   - HandleCommonShortcuts 统一响应全选、聚焦内容及清除选择等画布快捷键
// ============================================================================
#pragma once

#include <map>
#include <string>
#include <algorithm>
#include <yaml-cpp/yaml.h>
#include "imgui.h"
#include "ui/canvas/NodeCanvasView.h"
#include "document/EditorSupport.h"

namespace nodecanvas
{
    // ----------------------------------------------------------------------------
    // 画布模型抽象接口
    // ----------------------------------------------------------------------------
    // 定义节点画布的选区、快照状态、坐标与剪贴板重建契约
    class INodeCanvasModel
    {
    public:
        virtual ~INodeCanvasModel() = default;

        virtual bool HasNode(int id) const = 0;
        virtual void SelectAll() = 0;
        virtual void ClearSelection() = 0;
        virtual void NavigateToContent() = 0;
            // 序列化画布当前状态，供撤销重做快照保存与对比使用
            virtual std::string CaptureState() const = 0;
        virtual void RestoreState(const std::string& state) = 0;
        virtual ImVec2 GetNodePosition(int id) const = 0;
        virtual void SetNodePosition(int id, ImVec2 pos) = 0;

        // 按剪贴板节点规格创建实例并返回新 ID 供连线重映射
        virtual int CreateNodeFromClipboard(const YAML::Node& spec, int oldId, ImVec2 pos) = 0;
        virtual void CreateLinkFromClipboard(const YAML::Node& link,
            const std::map<int, int>& remap) = 0;
    };

    // ----------------------------------------------------------------------------
    // 剪贴板序列化与粘贴辅助
    // ----------------------------------------------------------------------------
    // 按鼠标画布坐标相对偏移重建节点与连线并返回旧新 ID 映射
    inline std::map<int, int> PasteNodes(INodeCanvasModel& model,
        const YAML::Node& root, ImVec2 mouseCanvas, bool& hasPos)
    {
        std::map<int, int> remap;
        hasPos = false;
        if (!root.IsMap() || !root["nodes"] || !root["nodes"].IsSequence())
            return remap;

        // 先计算源节点最小包围盒顶点，以保持多选粘贴时的相对布局
        ImVec2 minPos(FLT_MAX, FLT_MAX);
        for (const auto& yn : root["nodes"])
        {
            if (!yn["x"] || !yn["y"]) continue;
            minPos.x = std::min(minPos.x, yn["x"].as<float>());
            minPos.y = std::min(minPos.y, yn["y"].as<float>());
            hasPos = true;
        }

        int oldId = 0;
        for (const auto& yn : root["nodes"])
        {
            // 节点缺少 id 字段时按递增序号兜底，确保连线映射键有效
            oldId = yn["id"] ? yn["id"].as<int>() : oldId + 1;
            const ImVec2 oldPos(yn["x"] ? yn["x"].as<float>() : 0.0f,
                yn["y"] ? yn["y"].as<float>() : 0.0f);
            const ImVec2 pos = hasPos
                ? ImVec2(mouseCanvas.x + (oldPos.x - minPos.x),
                    mouseCanvas.y + (oldPos.y - minPos.y))
                : mouseCanvas;
            const int newId = model.CreateNodeFromClipboard(yn, oldId, pos);
            if (newId > 0)
                remap[oldId] = newId;
        }

        if (root["links"] && root["links"].IsSequence())
            for (const auto& yl : root["links"])
                model.CreateLinkFromClipboard(yl, remap);
        return remap;
    }

    // 将图类型标识与节点数据封装为带版本号的 YAML 剪贴板文本
    inline std::string EncodeClipboard(const char* graph, const YAML::Node& body)
    {
        YAML::Emitter out;
        out << YAML::BeginMap;
        out << YAML::Key << "type" << YAML::Value << "node_selection";
        out << YAML::Key << "graph" << YAML::Value << graph;
        out << YAML::Key << "version" << YAML::Value << 1;
        out << YAML::Key << "payload" << YAML::Value << body;
        out << YAML::EndMap;
        return out.c_str();
    }

    // 解析并校验剪贴板 YAML 文本，提取匹配目标图类型的载荷
    inline bool DecodeClipboard(const std::string& text, const char* graph, YAML::Node& body)
    {
        try
        {
            const YAML::Node root = YAML::Load(text);
            if (!root.IsMap())
                return false;
            const std::string type = root["type"] ? root["type"].as<std::string>() : "";
            const std::string g = root["graph"] ? root["graph"].as<std::string>() : "";
            if (type == "node_selection")
            {
                if (g != graph || !root["payload"])
                    return false;
                body = root["payload"];
                return true;
            }
            // 兼容未包裹 payload 的旧版 logic_nodes 与 video_nodes 格式
            if ((g == "logic" && type == "logic_nodes") ||
                (g == "video" && type == "video_nodes"))
            {
                body = root;
                return true;
            }
        }
        catch (...) {}
        return false;
    }

    // 将剪贴板文本解码后粘贴至当前鼠标所在的画布坐标位置
    inline bool PasteFromText(INodeCanvasModel& model, Canvas& canvas,
        const char* graph, const std::string& text)
    {
        if (text.empty())
            return false;
        YAML::Node body;
        if (!DecodeClipboard(text, graph, body))
            return false;
        bool hasPos = false;
        PasteNodes(model, body, canvas.ScreenToCanvas(ImGui::GetMousePos()), hasPos);
        return true;
    }

    // 消费面板待处理的粘贴请求并执行节点图粘贴
    inline bool PasteFromRequest(INodeCanvasModel& model, Canvas& canvas,
        const char* graph, const std::string& panelPath)
    {
        filepanel::ClipboardRequest req = filepanel::ClipboardRequest::None;
        std::string text;
        if (!filepanel::TakeClipboard(panelPath, req, text) ||
            req != filepanel::ClipboardRequest::Paste)
            return false;
        return PasteFromText(model, canvas, graph, text);
    }

    // ----------------------------------------------------------------------------
    // 通用画布快捷键处理
    // ----------------------------------------------------------------------------
    // 在画布聚焦且非文本输入态下响应全选、居中与取消选择快捷键
    inline void HandleCommonShortcuts(INodeCanvasModel& model, bool focused, bool textInput)
    {
        if (!focused || textInput)
            return;
        ImGuiIO& io = ImGui::GetIO();
        if (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_A))
            model.SelectAll();
        if (ImGui::IsKeyPressed(ImGuiKey_F) ||
            (io.KeyCtrl && ImGui::IsKeyPressed(ImGuiKey_0)))
            model.NavigateToContent();
        if (ImGui::IsKeyPressed(ImGuiKey_Escape))
            model.ClearSelection();
    }
}
