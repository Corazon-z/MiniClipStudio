// 这个模块验证编辑器素材模型和项目文件，不依赖人手操作窗口。
#pragma once
#include <filesystem>

/// 功能：生成测试素材并检查项目读写；参数：folder — 独占的空测试目录；返回：失败时抛异常。
void TestEditorProject(const std::filesystem::path& folder);

/// 功能：验证时间映射、分割、项目重开和导出；参数：folder — 独占的新测试目录；返回：失败时抛异常。
void TestSingleTrack(const std::filesystem::path& folder);
