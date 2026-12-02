// 用途：用作用域计时器累计转码各步骤耗时。
#pragma once
#include <chrono>
namespace miniclip {
// 利用析构自动记账，无论正常返回还是抛异常离开代码块，这一段经过的时间都会被累计。
class ScopedSeconds {
public:

    /**
     * 功能：记住当前时刻，退出作用域时累计耗时。
     * 参数：destination — 输出参数：累加耗时的秒数变量，必须比计时器活得更久。
     * 返回：无（构造函数）。
     */
    explicit ScopedSeconds(double& destination) : destination_(destination), start_(std::chrono::steady_clock::now()) {}

    /**
     * 功能：把本作用域耗时累加到调用方指标。
     * 参数：无。
     * 返回：无（析构函数）。
     */
    ~ScopedSeconds() { destination_ += std::chrono::duration<double>(std::chrono::steady_clock::now() - start_).count(); }
private:
    double& destination_;
    std::chrono::steady_clock::time_point start_;
};
}
