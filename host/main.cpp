#include "assets.h"
#include "attachments.h"
#include "mail/engine.h"
#include "mail/mime.h"
#include "mail/text.h"
#include "editor_view.h"
#include "files.h"
#include "mail_view.h"
#include "mail_window.h"
#include "shell.h"
#include "speech.h"
#include "title_bar.h"

#include <creact/creact.hpp>
#include <creact/creact_sdl.h>
#include <creact/modules/browser_layout.hpp>
#include <creact/modules/svg_raster.hpp>

#include <SDL3/SDL.h>
#include <SDL3/SDL_main.h>

#include <windows.h>

#include <dwmapi.h>
#include <shlobj_core.h>

#include <winrt/Windows.Data.Json.h>
#include <winrt/Windows.Foundation.h>
#include <winrt/Windows.Foundation.Collections.h>

#include <algorithm>
#include <cmath>
#include <deque>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {
    constexpr char kAppName[] = "RE:WTF";
    // The app's first name. It still names the data folder and the lock, so existing accounts stay
    // and an older copy can't open the same mailbox at the same time.
    constexpr char kAppFolder[] = "mailcreact";
    constexpr int kWidth = 1440;
    constexpr int kHeight = 900;
    constexpr int kMinWidth = 960;
    constexpr int kMinHeight = 560;
    constexpr float kMaxWaitSeconds = 1.0f;
    constexpr Uint64 kQueueTimeNS = 8'000'000; // leaves room to draw while thousands of mails come in
    constexpr size_t kLoadPerFrame = 100'000; // about 250 mails; more in one frame and the window stutters

    float positiveOr(float value, float fallback) { return value > 0.0f ? value : fallback; }

    using winrt::Windows::Data::Json::JsonObject;
    using winrt::Windows::Data::Json::JsonValue;

    // Work from the mail threads that has to happen on the main thread, in order.
    class MainQueue {
    public:
        // `load`: bytes handed to the UI, which only reads them when the next frame is made.
        void post(std::function<void()> work, size_t load = 0) {
            std::lock_guard lock(mutex_);
            work_.push_back({std::move(work), load});
            if (work_.size() > 1) return; // already woken
            SDL_Event wake{};
            wake.type = SDL_EVENT_USER;
            SDL_PushEvent(&wake);
        }

        // True when there is more to do.
        bool run() {
            const Uint64 end = SDL_GetTicksNS() + kQueueTimeNS;
            for (size_t load = 0;;) {
                Work next;
                {
                    std::lock_guard lock(mutex_);
                    if (work_.empty()) return false;
                    if (SDL_GetTicksNS() > end || load >= kLoadPerFrame) return true;
                    next = std::move(work_.front());
                    work_.pop_front();
                }
                load += next.load;
                next.run();
            }
        }

    private:
        struct Work {
            std::function<void()> run;
            size_t load = 0;
        };

        std::mutex mutex_;
        std::deque<Work> work_;
    };

    // Handles messages from React. Keep in sync with ui/src/bridge.ts.
    class AppRouter final : public creact::IBridgeRouter {
    public:
        AppRouter(SDL_Window *window, HWND handle, std::filesystem::path opened)
            : window_(window), handle_(handle), opened_(std::move(opened)) {}

        void attach(MailView *view) { view_ = view; }
        void attach(EditorView *editor) { editor_ = editor; }
        void attach(TitleBar *bar) { bar_ = bar; }
        void attach(Engine *engine) { engine_ = engine; }
        void attach(Shell *shell) { shell_ = shell; }
        void attach(Speech *speech) { speech_ = speech; }
        void attach(Assets *assets) { assets_ = assets; }
        void setLaunch(std::string mailto) { launch_ = std::move(mailto); }
        void onBarPlaced(std::function<void()> done) { barPlaced_ = std::move(done); }

        void onDispatch(std::string_view json) override {
            try {
                handle(JsonObject::Parse(winrt::to_hstring(json)));
            } catch (const winrt::hresult_error &error) {
                SDL_Log("bad message from UI: %s", winrt::to_string(error.message()).c_str());
            }
        }

        // The UI names a page and never an address, so it can open nothing but these.
        static void openRegistration(const std::string &payload, std::function<void(bool, std::string)> done) {
            static const std::map<std::string, const char *> pages{
                {"microsoft", "https://entra.microsoft.com/#view/Microsoft_AAD_RegisteredApps/ApplicationsListBlade/quickStartType~/null/sourceType/Microsoft_AAD_IAM"},
                {"googleServices", "https://console.cloud.google.com/flows/enableapi?apiid=calendar-json.googleapis.com,people.googleapis.com,tasks.googleapis.com,gmail.googleapis.com"},
                {"googleConsent", "https://console.cloud.google.com/auth/overview"},
                {"googleClient", "https://console.cloud.google.com/auth/clients"},
            };
            JsonObject request{nullptr};
            std::string page;
            if (JsonObject::TryParse(winrt::to_hstring(payload), request)) page = winrt::to_string(request.GetNamedString(L"page", L""));
            const auto found = pages.find(page);
            if (found != pages.end() && SDL_OpenURL(found->second)) done(true, "{}");
            else done(false, R"({"code":"failed","detail":""})");
        }

        void onQuery(std::string name, std::string payload, std::function<void(bool, std::string)> done) override {
            if (name == "app/info") {
                done(true, R"({"name":"RE:WTF","version":")" APP_VERSION R"("})");
            } else if (name == "app/launch") { // the address this program was started with, once
                done(true, R"({"mailto":)" + text::json(std::exchange(launch_, "")) + "}");
            } else if (name == "app/registration") {
                openRegistration(payload, std::move(done));
            } else if (name == "app/defaultMail") {
                if (Shell::offerForMail(text::wide(kAppFolder))) done(true, "{}");
                else done(false, R"({"code":"disk","detail":""})");
            } else if (name == "speech/start" || name == "speech/stop") {
                speak(name == "speech/start", payload, std::move(done));
            } else if (name == "photo/show") {
                JsonObject request{nullptr};
                std::string path;
                if (assets_ && JsonObject::TryParse(winrt::to_hstring(payload), request)) path = assets_->addPhoto(winrt::to_string(request.GetNamedString(L"data", L"")));
                done(true, R"({"src":)" + text::json(path) + "}");
            } else if (name == "files/text") {
                openText(std::move(done));
            } else if (name == "files/saveText") {
                saveText(payload, std::move(done));
            } else if (name == "mail/save") {
                saveMail(payload, std::move(done));
            } else if (name == "planner/open") {
                openPlan(payload, std::move(done));
            } else if (name == "planner/saveFile") {
                savePlan(payload, std::move(done));
            } else if (name == "attachment/open" || name == "attachment/save") {
                attachment(name == "attachment/open", payload, std::move(done));
            } else if (name == "files/importPst") {
                importPst(payload, std::move(done));
            } else if (name == "import/file") { // only for a file chosen here
                done(false, failure("failed", "unknown query"));
            } else if (name == "files/choose" || name == "files/dropped") {
                addFiles(name == "files/choose", payload, std::move(done));
            } else if (!engine_ || !engine_->query(name, payload, done)) {
                done(false, R"({"code":"failed","detail":"unknown query"})");
            }
        }

        // Kept until the UI says which draft they are for.
        void dropped(std::filesystem::path file) { dropped_.push_back(std::move(file)); }

        // The script of the editor sends files itself; anything else is for the UI. Gives the event to push.
        void onEditor(const std::string &json, const std::function<void(std::string)> &push) {
            try {
                const JsonObject message = JsonObject::Parse(winrt::to_hstring(json));
                if (message.GetNamedString(L"type") != L"file") return push(R"({"type":"editor/message","message":)" + json + "}");
                if (!engine_) return;
                message.SetNamedValue(L"type", message.GetNamedValue(L"mime"));
                message.SetNamedValue(L"id", JsonValue::CreateNumberValue(double(draft_)));
                engine_->query("outbox/addFile", winrt::to_string(message.Stringify()), [push, draft = draft_](bool ok, const std::string &result) {
                    push(ok ? R"({"type":"editor/files","id":)" + std::to_string(draft) + R"(,"files":)" + result + "}"
                            : R"({"type":"failed",)" + result.substr(1));
                });
            } catch (const winrt::hresult_error &) {
                SDL_Log("bad message from the editor");
            }
        }

    private:
        using Done = std::function<void(bool, std::string)>;

        static std::string failure(const std::string &code, const std::string &detail) {
            return R"({"code":)" + text::json(code) + R"(,"detail":)" + text::json(detail) + "}";
        }

        void importPst(const std::string &payload, Done done) {
            try {
                const JsonObject request = JsonObject::Parse(winrt::to_hstring(payload));
                const auto paths = files::choose(handle_, false, L"*.pst");
                if (paths.empty()) return done(false, failure("cancelled", ""));
                JsonObject job;
                job.SetNamedValue(L"account", JsonValue::CreateNumberValue(request.GetNamedNumber(L"account")));
                job.SetNamedValue(L"path", JsonValue::CreateStringValue(paths[0].wstring()));
                if (!engine_ || !engine_->query("import/file", winrt::to_string(job.Stringify()), done)) done(false, failure("failed", ""));
            } catch (const winrt::hresult_error &error) {
                done(false, failure("failed", winrt::to_string(error.message())));
            }
        }

        void addFiles(bool ask, const std::string &payload, Done done) {
            try {
                const auto draft = int64_t(JsonObject::Parse(winrt::to_hstring(payload)).GetNamedNumber(L"id"));
                const auto paths = ask ? files::choose(handle_, true) : std::exchange(dropped_, {});
                std::vector<Engine::File> found;
                for (const auto &path: paths) found.push_back({text::narrow(path.filename().wstring()), files::read(path)});
                if (!engine_) return done(false, failure("failed", ""));
                engine_->attach(draft, std::move(found), std::move(done));
            } catch (const winrt::hresult_error &error) {
                done(false, failure("failed", winrt::to_string(error.message())));
            } catch (const std::length_error &) {
                done(false, failure("tooLarge", ""));
            } catch (const std::exception &error) {
                done(false, failure("disk", text::clean(error.what())));
            }
        }

        void attachment(bool open, const std::string &payload, std::function<void(bool, std::string)> done) {
            const auto fail = [done](const std::string &code, const std::string &detail) {
                done(false, R"({"code":)" + text::json(code) + R"(,"detail":)" + text::json(detail) + "}");
            };
            int64_t id = 0;
            try {
                id = int64_t(JsonObject::Parse(winrt::to_hstring(payload)).GetNamedNumber(L"id"));
            } catch (const winrt::hresult_error &) {}
            if (!engine_ || id <= 0) return fail("failed", "bad request");

            engine_->file(id, [=, folder = opened_](bool ok, const std::string &code, const Engine::File &file) {
                if (!ok) return fail(code, "");
                try {
                    if (!open) {
                        const auto path = attachments::saveToDownloads(file.name, file.data);
                        done(true, R"({"name":)" + text::json(text::narrow(path.filename().wstring())) + "}");
                    } else if (attachments::isDangerous(file.name)) {
                        fail("dangerous", "");
                    } else if (attachments::open(folder, file.name, file.data)) {
                        done(true, "{}");
                    } else {
                        fail("noProgram", "");
                    }
                } catch (const std::exception &error) {
                    fail("disk", text::clean(error.what()));
                }
            });
        }

        // The whole mail as a file, where the user wants it.
        void saveMail(const std::string &payload, std::function<void(bool, std::string)> done) {
            const auto fail = [done](const std::string &code, const std::string &detail) {
                done(false, R"({"code":)" + text::json(code) + R"(,"detail":)" + text::json(detail) + "}");
            };
            int64_t id = 0;
            std::string name;
            try {
                const JsonObject request = JsonObject::Parse(winrt::to_hstring(payload));
                id = int64_t(request.GetNamedNumber(L"id"));
                name = winrt::to_string(request.GetNamedString(L"name"));
            } catch (const winrt::hresult_error &) {}
            if (!engine_ || id <= 0) return fail("failed", "bad request");
            engine_->raw(id, [=, owner = handle_](bool ok, const std::string &code, const Engine::File &file) {
                if (!ok) return fail(code, "");
                try {
                    const auto target = files::chooseTarget(owner, name + ".eml");
                    if (target) files::write(*target, file.data);
                    done(true, R"({"name":)" + text::json(target ? text::narrow(target->filename().wstring()) : "") + "}");
                } catch (const std::exception &error) {
                    fail("disk", text::clean(error.what()));
                }
            });
        }

        // Asks for a file with appointments or contacts and adds what is in it.
        void speak(bool start, const std::string &payload, Done done) {
            if (!speech_) return done(false, failure("failed", ""));
            if (!start) {
                speech_->stop();
                return done(true, "{}");
            }
            try {
                const JsonObject request = JsonObject::Parse(winrt::to_hstring(payload));
                speech_->start(winrt::to_string(request.GetNamedString(L"text")), winrt::to_string(request.GetNamedString(L"language")),
                               [done](bool ok) { done(ok, ok ? "{}" : failure("noVoice", "")); });
            } catch (const winrt::hresult_error &) {
                done(false, failure("failed", ""));
            }
        }

        // Settings and lists of people. The user picks the file.
        void openText(Done done) {
            try {
                const auto chosen = files::choose(handle_, false);
                if (chosen.empty()) return done(true, R"({"name":"","text":""})");
                std::string data = files::read(chosen.front());
                if (data.size() > 5'000'000) return done(false, failure("tooLarge", ""));
                if (data.starts_with("\xEF\xBB\xBF")) data.erase(0, 3);
                const bool utf8 = data.empty() || MultiByteToWideChar(CP_UTF8, MB_ERR_INVALID_CHARS, data.data(), int(data.size()), nullptr, 0) > 0;
                done(true, R"({"name":)" + text::json(text::narrow(chosen.front().filename().wstring())) + R"(,"text":)" +
                               text::json(mime::toUtf8(utf8 ? "utf-8" : "windows-1252", data)) + "}");
            } catch (const std::length_error &) {
                done(false, failure("tooLarge", ""));
            } catch (const std::exception &) {
                done(false, failure("disk", ""));
            }
        }

        void saveText(const std::string &payload, Done done) {
            try {
                const JsonObject file = JsonObject::Parse(winrt::to_hstring(payload));
                const auto target = files::chooseTarget(handle_, winrt::to_string(file.GetNamedString(L"name")));
                if (target) files::write(*target, winrt::to_string(file.GetNamedString(L"text")));
                done(true, R"({"name":)" + text::json(target ? text::narrow(target->filename().wstring()) : "") + "}");
            } catch (const std::exception &) {
                done(false, failure("disk", ""));
            } catch (const winrt::hresult_error &) {
                done(false, failure("failed", ""));
            }
        }

        void openPlan(const std::string &payload, std::function<void(bool, std::string)> done) {
            const auto fail = [&done](const std::string &code) { done(false, R"({"code":")" + code + R"(","detail":""})"); };
            if (!engine_) return fail("failed");
            try {
                const auto chosen = files::choose(handle_, false);
                if (chosen.empty()) return done(true, R"({"id":0})");
                JsonObject request = JsonObject::Parse(winrt::to_hstring(payload));
                request.SetNamedValue(L"data", JsonValue::CreateStringValue(winrt::to_hstring(files::read(chosen.front()))));
                engine_->query("planner/import", winrt::to_string(request.Stringify()), done);
            } catch (const std::length_error &) {
                fail("tooLarge");
            } catch (const std::exception &) {
                fail("disk");
            } catch (const winrt::hresult_error &) {
                fail("format");
            }
        }

        void savePlan(const std::string &payload, std::function<void(bool, std::string)> done) {
            if (!engine_) return done(false, R"({"code":"failed","detail":""})");
            engine_->query("planner/export", payload, [done, owner = handle_](bool ok, const std::string &result) {
                if (!ok) return done(false, result);
                try {
                    const JsonObject file = JsonObject::Parse(winrt::to_hstring(result));
                    const auto part = [&](const wchar_t *key) { return winrt::to_string(file.GetNamedString(key)); };
                    const auto target = files::chooseTarget(owner, part(L"name") + "." + part(L"extension"));
                    if (target) files::write(*target, part(L"data"));
                    done(true, R"({"name":)" + text::json(target ? text::narrow(target->filename().wstring()) : "") + "}");
                } catch (const std::exception &) {
                    done(false, R"({"code":"disk","detail":""})");
                } catch (const winrt::hresult_error &) {
                    done(false, R"({"code":"failed","detail":""})");
                }
            });
        }

        void handle(const JsonObject &message) {
            const std::string type = winrt::to_string(message.GetNamedString(L"type"));
            if (type == "mail/show") {
                if (view_) {
                    view_->show(winrt::to_string(message.GetNamedString(L"html")),
                                message.GetNamedBoolean(L"allowImages"), message.GetNamedBoolean(L"askLinks"));
                }
            } else if (type == "link/open") {
                openExternal(message.GetNamedString(L"url"));
            } else if (type == "mail/place") {
                place(message);
            } else if (type == "mail/window") {
                MailWindow::open(text::narrow((opened_.parent_path() / "webview").wstring()), std::wstring(message.GetNamedString(L"title")),
                                 winrt::to_string(message.GetNamedString(L"html")), message.GetNamedBoolean(L"allowImages"));
            } else if (type == "shell/tray") {
                if (shell_) shell_->setTray(message.GetNamedBoolean(L"on"), std::wstring(message.GetNamedString(L"open")),
                                            std::wstring(message.GetNamedString(L"write")), std::wstring(message.GetNamedString(L"quit")));
            } else if (type == "shell/counter") {
                if (shell_) shell_->setCounter(int(message.GetNamedNumber(L"count")));
            } else if (type == "shell/notify") {
                if (shell_) shell_->notify(message);
            } else if (type == "mail/menu") {
                if (view_) view_->answerMenu(int(message.GetNamedNumber(L"token")), int(message.GetNamedNumber(L"item")));
            } else if (type == "text/key") {
                pressText(winrt::to_string(message.GetNamedString(L"key")));
            } else if (type == "mail/selectAll") {
                if (view_) view_->selectAll();
            } else if (type == "mail/print") {
                if (view_) view_->print();
            } else if (type.starts_with("editor/")) {
                if (editor_) editor(type, message);
            } else if (type == "window/bar") {
                placeBar(message);
            } else if (type == "window/minimize") {
                SDL_MinimizeWindow(window_);
            } else if (type == "window/maximize") {
                if (SDL_GetWindowFlags(window_) & SDL_WINDOW_MAXIMIZED) SDL_RestoreWindow(window_);
                else SDL_MaximizeWindow(window_);
            } else if (type == "window/close") {
                SDL_Event quit{};
                quit.type = SDL_EVENT_QUIT;
                SDL_PushEvent(&quit);
            } else {
                SDL_Log("unknown message: %s", type.c_str()); // only the type, the rest may be private
            }
        }

        // The menu of a text field: the same as Ctrl with this letter on the keyboard.
        void pressText(const std::string &key) {
            const SDL_Keycode code = key == "x" ? SDLK_X : key == "c" ? SDLK_C : key == "v" ? SDLK_V : key == "a" ? SDLK_A : SDLK_UNKNOWN;
            if (code == SDLK_UNKNOWN) return;
            SDL_Event event{};
            event.key.windowID = SDL_GetWindowID(window_);
            event.key.key = code;
            event.key.scancode = SDL_GetScancodeFromKey(code, nullptr);
            event.key.mod = SDL_KMOD_LCTRL;
            for (const bool down: {true, false}) {
                event.type = down ? SDL_EVENT_KEY_DOWN : SDL_EVENT_KEY_UP;
                event.key.down = down;
                SDL_PushEvent(&event);
            }
        }

        void place(const JsonObject &message) {
            if (!view_) return;
            view_->place(rect<MailView::Rect>(message.GetNamedObject(L"area")), rects<MailView::Rect>(message, L"holes"));
            view_->setVisible(message.GetNamedBoolean(L"visible"));
        }

        void editor(const std::string &type, const JsonObject &message) {
            if (type == "editor/open") {
                draft_ = int64_t(message.GetNamedNumber(L"id"));
                editor_->open(winrt::to_string(message.GetNamedObject(L"message").Stringify()), message.GetNamedBoolean(L"allowImages"));
            } else if (type == "editor/send") {
                editor_->send(winrt::to_string(message.GetNamedObject(L"message").Stringify()));
            } else if (type == "editor/place") {
                editor_->place(rect<web::Rect>(message.GetNamedObject(L"area")), rects<web::Rect>(message, L"holes"));
                editor_->setVisible(message.GetNamedBoolean(L"visible"));
            } else if (type == "editor/menu") {
                editor_->answerMenu(int(message.GetNamedNumber(L"token")), int(message.GetNamedNumber(L"item")));
            } else if (type == "editor/focus") {
                editor_->focus();
            } else if (type == "editor/close") {
                editor_->close();
                draft_ = 0;
            }
        }

        void placeBar(const JsonObject &message) {
            if (!bar_) return;
            bar_->setAreas({rect<TitleBar::Rect>(message.GetNamedObject(L"bar")),
                            rects<TitleBar::Rect>(message, L"controls"),
                            rect<TitleBar::Rect>(message.GetNamedObject(L"maximize"))});
            if (barPlaced_) barPlaced_();
        }

        // UI pixels to physical pixels.
        template<class Rect>
        Rect rect(const JsonObject &json) const {
            const double scale = positiveOr(SDL_GetWindowDisplayScale(window_), 1.0f);
            const auto px = [&](const wchar_t *name) { return int(std::lround(json.GetNamedNumber(name) * scale)); };
            return {px(L"x"), px(L"y"), px(L"width"), px(L"height")};
        }

        template<class Rect>
        std::vector<Rect> rects(const JsonObject &message, const wchar_t *name) const {
            std::vector<Rect> result;
            for (const auto &item: message.GetNamedArray(name)) result.push_back(rect<Rect>(item.GetObject()));
            return result;
        }

        SDL_Window *window_;
        HWND handle_;
        std::filesystem::path opened_;
        std::vector<std::filesystem::path> dropped_;
        int64_t draft_ = 0; // the one in the editor
        Speech *speech_ = nullptr;
        Assets *assets_ = nullptr;
        Shell *shell_ = nullptr;
        std::string launch_;
        Engine *engine_ = nullptr;
        MailView *view_ = nullptr;
        EditorView *editor_ = nullptr;
        TitleBar *bar_ = nullptr;
        std::function<void()> barPlaced_;
    };

    void applyWindowSize(creact::Host &host, SDL_Window *window) {
        int w = 0, h = 0;
        SDL_GetWindowSizeInPixels(window, &w, &h);
        if (w <= 0 || h <= 0) return; // minimized

        const float scale = positiveOr(SDL_GetWindowDisplayScale(window), 1.0f);
        host.resize(int(w / scale), int(h / scale), scale);
    }

    void connectPlatform(creact::Host &host, SDL_Window *window) {
        host.setOpenUrl([](const std::string &url) { return openExternal(winrt::to_hstring(url)); });
        host.setCursorSink([](creact_cursor shape) { creact_sdl_set_cursor(shape); });

        host.setTextInputSink([window](bool active, float x, float y, float w, float h, float caretX) {
            if (!active) {
                SDL_StopTextInput(window);
                return;
            }
            const float toWindow = positiveOr(SDL_GetWindowDisplayScale(window), 1.0f) /
                                   positiveOr(SDL_GetWindowPixelDensity(window), 1.0f);
            const SDL_Rect area{int(x * toWindow), int(y * toWindow), int(w * toWindow), int(h * toWindow)};
            SDL_SetTextInputArea(window, &area, int(caretX * toWindow));
            SDL_StartTextInput(window);
        });

        host.setClipboard([](std::string_view text) { return SDL_SetClipboardText(std::string(text).c_str()); },
                          [](creact::Host::ClipboardReadDone done) {
                              char *text = SDL_GetClipboardText();
                              done(text ? std::optional<std::string>(text) : std::nullopt);
                              SDL_free(text);
                          });
    }

    // Tells the UI whether Windows is set to reduced motion.
    void applyWindowsPreferences(creact::Host &host) {
        creact::PlatformConventions conventions;
        conventions.platform = "windows";

        BOOL animations = TRUE;
        SystemParametersInfoW(SPI_GETCLIENTAREAANIMATION, 0, &animations, 0);
        conventions.reducedMotion = !animations;

        host.setPlatformConventions(conventions);
    }

    void render(creact::Host &host, SDL_GPUDevice *device, SDL_Window *window) {
        SDL_GPUCommandBuffer *cmd = SDL_AcquireGPUCommandBuffer(device);
        if (!cmd) return;

        SDL_GPUTexture *target = nullptr;
        Uint32 w = 0, h = 0;
        if (SDL_WaitAndAcquireGPUSwapchainTexture(cmd, window, &target, &w, &h) && target) {
            SDL_GPUColorTargetInfo clear{};
            clear.texture = target;
            clear.clear_color = {0.03f, 0.03f, 0.04f, 1.0f};
            clear.load_op = SDL_GPU_LOADOP_CLEAR;
            clear.store_op = SDL_GPU_STOREOP_STORE;
            SDL_EndGPURenderPass(SDL_BeginGPURenderPass(cmd, &clear, 1, nullptr));
            host.renderInto(cmd, target, int(w), int(h));
        }
        SDL_SubmitGPUCommandBuffer(cmd);
    }

    // Lets the UI show the right icon on its maximize button.
    void pushWindowState(creact::Host &host, SDL_Window *window) {
        JsonObject message;
        message.SetNamedValue(L"type", JsonValue::CreateStringValue(L"window/state"));
        message.SetNamedValue(
            L"maximized", JsonValue::CreateBooleanValue((SDL_GetWindowFlags(window) & SDL_WINDOW_MAXIMIZED) != 0));
        host.pushEvent(winrt::to_string(message.Stringify()));
    }

    struct Frame {
        creact::Host &host;
        SDL_GPUDevice *device;
        SDL_Window *window;
        Uint64 last = SDL_GetTicksNS();
        bool busy = false;

        void advance() {
            if (busy) return;
            busy = true;
            const Uint64 now = SDL_GetTicksNS();
            host.tick(float(double(now - last) / 1e9));
            last = now;
            if (host.needsRedraw()) render(host, device, window);
            busy = false;
        }
    };

    // Windows blocks the normal loop while the user drags a window edge. SDL still
    // reports exposes from inside that drag, so draw from here to keep up.
    bool drawDuringResize(void *context, SDL_Event *event) {
        auto &frame = *static_cast<Frame *>(context);
        if (event->type == SDL_EVENT_WINDOW_EXPOSED && event->window.data1 == 1 && !frame.busy) {
            applyWindowSize(frame.host, frame.window);
            frame.advance();
        }
        return true;
    }

    void run(creact::Host &host, SDL_GPUDevice *device, SDL_Window *window, MainQueue &queue, AppRouter &router, const Shell &shell) {
        Frame frame{host, device, window};
        SDL_AddEventWatch(drawDuringResize, &frame);
        bool behind = false;
        for (bool running = true; running;) {
            // Sleep until there is input or the next timer or animation is due.
            const float wait = behind ? 0.0f : std::clamp(host.nextDeadlineSeconds(), 0.0f, kMaxWaitSeconds);
            SDL_Event event;
            bool pending = SDL_WaitEventTimeout(&event, int(wait * 1000.0f));
            for (; pending; pending = SDL_PollEvent(&event)) {
                if (event.type == SDL_EVENT_QUIT) {
                    if (shell.staysOnClose()) SDL_HideWindow(window);
                    else running = false;
                }

                if (event.type == SDL_EVENT_WINDOW_PIXEL_SIZE_CHANGED ||
                    event.type == SDL_EVENT_WINDOW_DISPLAY_SCALE_CHANGED) {
                    applyWindowSize(host, window);
                }
                if (event.type == SDL_EVENT_WINDOW_MAXIMIZED || event.type == SDL_EVENT_WINDOW_RESTORED) {
                    pushWindowState(host, window);
                }

                if (event.type == SDL_EVENT_DROP_FILE && event.drop.data) router.dropped(text::wide(event.drop.data));
                if (event.type == SDL_EVENT_DROP_COMPLETE) host.pushEvent(R"({"type":"files/dropped"})");

                creact_event translated{};
                if (creact_event_from_sdl(&event, SDL_GetWindowPixelDensity(window), &translated)) {
                    host.handleEvent(translated);
                }
            }
            behind = queue.run();
            if (running) frame.advance();
        }
        SDL_RemoveEventWatch(drawDuringResize, &frame);
    }

    // Settings of the window and the UI.
    std::string dataDir() {
        char *path = SDL_GetPrefPath(nullptr, kAppFolder);
        std::string result = path ? path : "";
        SDL_free(path);
        return result;
    }

    // Mail stays on this computer: this folder does not travel along with a Windows profile.
    std::filesystem::path mailDir() {
        PWSTR folder = nullptr;
        const HRESULT found = SHGetKnownFolderPath(FOLDERID_LocalAppData, 0, nullptr, &folder);
        std::filesystem::path result = SUCCEEDED(found) ? std::filesystem::path(folder) / kAppFolder : std::filesystem::path();
        CoTaskMemFree(folder);
        std::error_code failed;
        if (!result.empty()) std::filesystem::create_directories(result, failed);
        return failed ? std::filesystem::path() : result;
    }

    std::string utf8(const std::filesystem::path &path) { return text::narrow(path.wstring()); }

    // Two copies would both write to the same mailbox. Brings the first one forward instead.
    bool isFirstCopy(const std::string &mailto) {
        CreateMutexW(nullptr, FALSE, (L"Local\\" + text::wide(kAppFolder)).c_str()); // until the program ends
        if (GetLastError() != ERROR_ALREADY_EXISTS) return true;
        Shell::handOver(text::wide(kAppFolder), text::wide(mailto));
        return false;
    }

    HWND nativeHandle(SDL_Window *window) {
        return static_cast<HWND>(
            SDL_GetPointerProperty(SDL_GetWindowProperties(window), SDL_PROP_WINDOW_WIN32_HWND_POINTER, nullptr));
    }

    // Feeds the mouse over the maximize button back into the normal event queue.
    TitleBar::Events titleBarEvents(SDL_Window *window) {
        const SDL_WindowID id = SDL_GetWindowID(window);
        const auto toWindow = [window](int pixels) {
            return float(pixels) / positiveOr(SDL_GetWindowPixelDensity(window), 1.0f);
        };

        TitleBar::Events events;
        events.move = [=](int x, int y) {
            SDL_Event event{};
            event.type = SDL_EVENT_MOUSE_MOTION;
            event.motion.windowID = id;
            event.motion.x = toWindow(x);
            event.motion.y = toWindow(y);
            SDL_PushEvent(&event);
        };
        events.button = [=](int x, int y, bool down) {
            SDL_Event event{};
            event.type = down ? SDL_EVENT_MOUSE_BUTTON_DOWN : SDL_EVENT_MOUSE_BUTTON_UP;
            event.button.windowID = id;
            event.button.button = SDL_BUTTON_LEFT;
            event.button.down = down;
            event.button.clicks = 1;
            event.button.x = toWindow(x);
            event.button.y = toWindow(y);
            SDL_PushEvent(&event);
        };
        events.leave = [=] {
            SDL_Event event{};
            event.type = SDL_EVENT_WINDOW_MOUSE_LEAVE;
            event.window.windowID = id;
            SDL_PushEvent(&event);
        };
        return events;
    }

    // The position goes to the UI in its own pixels.
    std::function<void(web::MenuRequest)> menuEvent(const wchar_t *type, creact::Host &host, SDL_Window *window) {
        return [type, &host, window](const web::MenuRequest &request) {
            const auto text = [](const std::string &value) { return JsonValue::CreateStringValue(winrt::to_hstring(value)); };
            const double scale = positiveOr(SDL_GetWindowDisplayScale(window), 1.0f);
            winrt::Windows::Data::Json::JsonArray items;
            for (const web::MenuItem &item: request.items) {
                JsonObject one;
                one.SetNamedValue(L"id", JsonValue::CreateNumberValue(item.id));
                one.SetNamedValue(L"name", text(item.name));
                one.SetNamedValue(L"enabled", JsonValue::CreateBooleanValue(item.enabled));
                items.Append(one);
            }
            winrt::Windows::Data::Json::JsonArray suggestions;
            for (const std::string &word: request.suggestions) suggestions.Append(text(word));
            JsonObject message;
            message.SetNamedValue(L"type", JsonValue::CreateStringValue(type));
            message.SetNamedValue(L"suggestions", suggestions);
            message.SetNamedValue(L"token", JsonValue::CreateNumberValue(request.token));
            message.SetNamedValue(L"x", JsonValue::CreateNumberValue(request.at.x / scale));
            message.SetNamedValue(L"y", JsonValue::CreateNumberValue(request.at.y / scale));
            message.SetNamedValue(L"editable", JsonValue::CreateBooleanValue(request.editable));
            message.SetNamedValue(L"selection", JsonValue::CreateBooleanValue(request.selection));
            message.SetNamedValue(L"link", text(request.link));
            message.SetNamedValue(L"items", items);
            host.pushEvent(winrt::to_string(message.Stringify()));
        };
    }

    MailView::Events mailViewEvents(creact::Host &host) {
        const auto push = [&host](const JsonObject &message) {
            host.pushEvent(winrt::to_string(message.Stringify()));
        };
        const auto typed = [](const wchar_t *type) {
            JsonObject message;
            message.SetNamedValue(L"type", JsonValue::CreateStringValue(type));
            return message;
        };

        MailView::Events events;
        events.ready = [=](bool ok, const std::string &error) {
            if (!ok) SDL_Log("mail view unavailable: %s", error.c_str());
            JsonObject message = typed(L"mail/ready");
            message.SetNamedValue(L"ok", JsonValue::CreateBooleanValue(ok));
            push(message);
        };
        events.key = [=](const MailView::Key &key) {
            JsonObject message = typed(L"mail/key");
            message.SetNamedValue(L"key", JsonValue::CreateStringValue(winrt::to_hstring(key.name)));
            message.SetNamedValue(L"ctrl", JsonValue::CreateBooleanValue(key.ctrl));
            message.SetNamedValue(L"shift", JsonValue::CreateBooleanValue(key.shift));
            push(message);
        };
        events.focused = [=] { push(typed(L"mail/focus")); };
        events.blockedImages = [=](int count) {
            JsonObject message = typed(L"mail/blockedImages");
            message.SetNamedValue(L"count", JsonValue::CreateNumberValue(count));
            push(message);
        };
        events.link = [=](const std::string &url) {
            JsonObject message = typed(L"mail/link");
            message.SetNamedValue(L"url", JsonValue::CreateStringValue(winrt::to_hstring(url)));
            push(message);
        };
        return events;
    }

    int fail(const char *what, const char *detail) {
        SDL_Log("%s: %s", what, detail);
        SDL_ShowSimpleMessageBox(SDL_MESSAGEBOX_ERROR, what, detail, nullptr);
        return 1;
    }

    int runApp(SDL_GPUDevice *device, SDL_Window *window, const std::string &mailto) {
        const std::filesystem::path mail = mailDir();
        if (mail.empty()) return fail("No place to keep mail", "The folder for local app data is not available.");
        const std::filesystem::path opened = mail / "opened";
        attachments::clear(opened);

        MainQueue queue;
        AppRouter router(window, nativeHandle(window), opened);
        const std::string data = dataDir();
        const float scale = positiveOr(SDL_GetWindowDisplayScale(window), 1.0f);

        Assets assets(text::wide(std::string(SDL_GetBasePath()) + "ui"));
        router.attach(&assets);
        creact::Host::CreateInfo info;
        info.backend = CREACT_RENDER_BACKEND_SDL3GPU;
        info.nativeWindow = window;
        info.nativeDevice = device;
        info.logicalWidth = kWidth;
        info.logicalHeight = kHeight;
        info.deviceScale = scale;
        info.assetsRoot = std::string(SDL_GetBasePath()) + "ui";
        info.assetSource = &assets;
        info.router = &router;
        info.storageDir = data + "ui";
        // creact allows 64 MB by default, which a large mailbox outgrows.
        info.jsMemoryLimitBytes = size_t{1} << 30;
        info.enableHotReload = true;
        info.modules = {creact::browserLayout(), creact::svgRaster()};

        creact::Host host(std::move(info));
        if (!host.ok()) return fail("creact could not start", host.lastError());

        connectPlatform(host, window);
        host.setWake([] {
            SDL_Event wake{};
            wake.type = SDL_EVENT_USER;
            SDL_PushEvent(&wake);
        });
        applyWindowsPreferences(host);
        applyWindowSize(host, window);
        host.setOpen(true);

        MailView::Events reading = mailViewEvents(host);
        reading.menu = menuEvent(L"mail/menu", host, window);
        MailView mailView(nativeHandle(window), utf8(mail / "webview"), std::move(reading));
        const auto push = [&host](std::string json) { host.pushEvent(json); };
        EditorView::Events editing;
        editing.ready = [=](bool ok) { push(std::string(R"({"type":"editor/ready","ok":)") + (ok ? "true}" : "false}")); };
        editing.message = [&router, push](const std::string &json) { router.onEditor(json, push); };
        editing.key = [keys = mailViewEvents(host).key](const web::Key &key) { keys(key); };
        editing.focused = [=] { push(R"({"type":"mail/focus"})"); };
        editing.menu = menuEvent(L"editor/menu", host, window);
        EditorView editorView(nativeHandle(window), utf8(mail / "webview"), std::move(editing));
        router.attach(&editorView);
        TitleBar titleBar(nativeHandle(window), titleBarEvents(window));
        router.attach(&mailView);
        router.attach(&titleBar);
        router.onBarPlaced([&] { pushWindowState(host, window); });

        std::unique_ptr<Engine> engine;
        try {
            engine = std::make_unique<Engine>(utf8(mail / "mail.db"),
                                              Engine::Output{[&](std::string json) {
                                                                 const size_t load = json.size();
                                                                 queue.post([&host, json = std::move(json)] { host.pushEvent(json); }, load);
                                                             },
                                                             [&](std::function<void()> work) { queue.post(std::move(work)); },
                                                             [&](std::string url) { queue.post([url = std::move(url)] { SDL_OpenURL(url.c_str()); }); }});
        } catch (const std::exception &error) {
            return fail("The local mailbox could not be opened", error.what());
        }
        router.attach(engine.get());
        Shell shell(nativeHandle(window), text::wide(kAppFolder), push, [&queue](std::function<void()> work) { queue.post(std::move(work)); });
        router.attach(&shell);
        Speech speech([&queue](std::function<void()> work) { queue.post(std::move(work)); });
        router.attach(&speech);
        router.setLaunch(mailto);
        run(host, device, window, queue, router, shell);
        MailWindow::closeAll();
        router.attach(static_cast<Speech *>(nullptr));
        router.attach(static_cast<Shell *>(nullptr));
        router.attach(static_cast<Engine *>(nullptr));
        engine.reset();
        router.attach(static_cast<MailView *>(nullptr));
        router.attach(static_cast<EditorView *>(nullptr));
        router.attach(static_cast<TitleBar *>(nullptr));

        return 0;
    }
}

int main(int count, char *arguments[]) {
    const std::string mailto = count > 1 && text::startsWithNoCase(arguments[1], "mailto:") ? arguments[1] : "";
    creact_log_use_sdl_sink();
    if (!isFirstCopy(mailto)) return 0;
    winrt::init_apartment(winrt::apartment_type::single_threaded); // WebView2 needs an STA
    if (!SDL_Init(SDL_INIT_VIDEO)) return fail("SDL_Init failed", SDL_GetError());

    const float scale = positiveOr(SDL_GetDisplayContentScale(SDL_GetPrimaryDisplay()), 1.0f);
    SDL_Window *window =
        SDL_CreateWindow(kAppName, int(kWidth * scale), int(kHeight * scale), SDL_WINDOW_RESIZABLE);
    if (window) {
        SDL_SetWindowMinimumSize(window, int(kMinWidth * scale), int(kMinHeight * scale));
        const BOOL dark = TRUE;
        DwmSetWindowAttribute(nativeHandle(window), DWMWA_USE_IMMERSIVE_DARK_MODE, &dark, sizeof dark);
    }
    SDL_GPUDevice *device =
        window ? SDL_CreateGPUDevice(SDL_GPU_SHADERFORMAT_DXIL | SDL_GPU_SHADERFORMAT_DXBC, false, nullptr) : nullptr;

    int result = 1;
    if (device && SDL_ClaimWindowForGPUDevice(device, window)) {
        result = runApp(device, window, mailto);
        SDL_ReleaseWindowFromGPUDevice(device, window);
    } else {
        fail("Could not open a window or GPU device", SDL_GetError());
    }

    creact_sdl_release_cursors();
    SDL_DestroyGPUDevice(device);
    SDL_DestroyWindow(window);
    SDL_Quit();

    return result;
}
