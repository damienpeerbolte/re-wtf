#pragma once

#include <functional>
#include <memory>
#include <string>

// Reads text aloud with the voices of Windows, on this computer.
class Speech {
public:
    // Runs work on the main thread.
    explicit Speech(std::function<void(std::function<void()>)> post);
    ~Speech();

    // done is called once: when it has read everything, or was stopped. False: there is no voice.
    void start(const std::string &text, const std::string &language, std::function<void(bool)> done);
    void stop();

private:
    struct State;
    std::shared_ptr<State> state_;
};
