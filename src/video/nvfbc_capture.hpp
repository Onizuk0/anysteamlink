#pragma once
#include "video/pipeline.hpp"
#include <memory>

namespace asl {
class NvFbcCapture {
public:
    NvFbcCapture();
    ~NvFbcCapture();
    bool init(int fps);
    bool grab(CapturedFrame&);
private:
    struct State;
    std::unique_ptr<State> state_;
};
}
