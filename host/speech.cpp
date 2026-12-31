#include "speech.h"

#include <windows.h>

#include <winrt/Windows.Foundation.Collections.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Media.Core.h>
#include <winrt/Windows.Media.Playback.h>
#include <winrt/Windows.Media.SpeechSynthesis.h>
#include <winrt/Windows.Storage.Streams.h>

#include <utility>

using namespace winrt::Windows::Media;

struct Speech::State {
    std::function<void(std::function<void()>)> post;
    Playback::MediaPlayer player{nullptr};
    std::function<void(bool)> done;
    int turn = 0; // what belongs to an earlier text is ignored

    void end(bool ok) {
        ++turn;
        if (player) player.Close();
        player = nullptr;
        if (const auto call = std::exchange(done, nullptr)) call(ok);
    }
};

Speech::Speech(std::function<void(std::function<void()>)> post) : state_(std::make_shared<State>()) { state_->post = std::move(post); }

Speech::~Speech() {
    state_->done = nullptr;
    state_->end(false);
}

void Speech::stop() { state_->end(true); }

void Speech::start(const std::string &text, const std::string &language, std::function<void(bool)> done) {
    stop();
    state_->done = std::move(done);
    const std::weak_ptr<State> weak = state_;
    // Calls back on the main thread, unless another text came in between.
    const auto later = [weak, turn = state_->turn, post = state_->post](std::function<void(State &)> work) {
        post([=] {
            if (const auto state = weak.lock(); state && state->turn == turn) work(*state);
        });
    };
    try {
        const SpeechSynthesis::SpeechSynthesizer voice;
        for (const auto &one: SpeechSynthesis::SpeechSynthesizer::AllVoices()) {
            if (!winrt::to_string(one.Language()).starts_with(language)) continue;
            voice.Voice(one);
            break;
        }
        voice.SynthesizeTextToStreamAsync(winrt::to_hstring(text)).Completed([later](const auto &task, winrt::Windows::Foundation::AsyncStatus status) {
            if (status != winrt::Windows::Foundation::AsyncStatus::Completed) return later([](State &state) { state.end(false); });
            const auto stream = task.GetResults();
            later([later, stream](State &state) {
                try {
                    state.player = Playback::MediaPlayer();
                    state.player.CommandManager().IsEnabled(false); // no media panel with the text of a mail
                    state.player.MediaEnded([later](const auto &, const auto &) { later([](State &now) { now.end(true); }); });
                    state.player.MediaFailed([later](const auto &, const auto &) { later([](State &now) { now.end(false); }); });
                    state.player.Source(Core::MediaSource::CreateFromStream(stream, stream.ContentType()));
                    state.player.Play();
                } catch (const winrt::hresult_error &) {
                    state.end(false);
                }
            });
        });
    } catch (const winrt::hresult_error &) {
        state_->end(false);
    }
}
