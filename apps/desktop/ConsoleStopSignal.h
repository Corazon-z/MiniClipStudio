// 用途：把窗口模式的Ctrl+C转换为正常停止、保存和退出请求。
#pragma once
#include <Windows.h>
#include <atomic>
#include <cstdio>
#include <stdexcept>

namespace miniclip {
class ConsoleStopSignal {
public:

    /**
     * 功能：登记窗口模式的控制台停止处理器。
     * 参数：无。
     * 返回：无（构造函数）。
     */
    ConsoleStopSignal() {
        requested_.store(false);
        if (!SetConsoleCtrlHandler(OnConsole, TRUE))
            throw std::runtime_error("Install GUI console stop handler failed");
    }

    /**
     * 功能：撤销窗口模式的控制台停止处理器。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~ConsoleStopSignal() {
        if (!SetConsoleCtrlHandler(OnConsole, FALSE))
            std::fputs("Remove GUI console stop handler failed\n", stderr);
    }
    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    ConsoleStopSignal(const ConsoleStopSignal&) = delete;
    /**
     * 功能：禁止复制本对象，避免重复释放资源或重复管理线程。
     * 参数：第1项（未命名） — 被禁止复制的同类对象。
     * 返回：不可调用（已用= delete禁用）。
     */
    ConsoleStopSignal& operator=(const ConsoleStopSignal&) = delete;

    /**
     * 功能：取走控制台退出请求，并将请求标志复位。
     * 参数：无。
     * 返回：是否曾收到退出请求；本次读取同时清除请求。
     */
    static bool TakeRequest() { return requested_.exchange(false); }
private:

    /**
     * 功能：接收Ctrl+C或Ctrl+Break，只设置停止请求。
     * 参数：event — Windows控制台事件类型。
     * 返回：TRUE表示已接管该事件，FALSE表示交给其他处理器。
     */
    static BOOL WINAPI OnConsole(DWORD event) {
        if (event != CTRL_C_EVENT && event != CTRL_BREAK_EVENT) return FALSE;
        requested_.store(true);
        return TRUE;
    }
    static inline std::atomic<bool> requested_{false};
};
}
