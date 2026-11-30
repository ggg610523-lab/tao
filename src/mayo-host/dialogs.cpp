// SPDX-License-Identifier: GPL-3.0-only
// Native Mayonnaise file chooser. Reef's Open/Save panels ask the host for
// paths and for the values of extra controls. Those controls are built from
// real Mayo widgets: boolean choices are ToggleView switches and choices with
// alternatives are PickerViews. No app-drawn fake dialog is involved.

#include "app.hpp"
#include "interface.h"

#include <core/window_impl.hpp>

#include <mayonnaise/mayonnaise.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <memory>
#include <optional>
#include <string>
#include <vector>

namespace mayo_host {
namespace {

namespace fs = std::filesystem;

using FileAnswer = void (*)(void* context, const char* const* paths, unsigned count, const char* const* options);

struct ChoiceState {
    std::string id;
    std::string label;
    std::string selected;
    std::vector<std::string> optionIds;
    std::vector<std::string> optionLabels;
    std::optional<mayo::Toggle> toggle;
    std::optional<mayo::Picker> picker;
    bool isToggle = false;
};

class HostFileChooserView final : public mayo::Widget {
public:
    HostFileChooserView(const reef_ui_file_chooser_request& request, FileAnswer answer, void* context,
                        std::shared_ptr<bool> alive, mayo::Window* window)
        : m_answer(answer)
        , m_context(context)
        , m_alive(std::move(alive))
        , m_window(window)
        , m_pathField("Folder")
        , m_nameField("File name")
    {
        m_mode = request.mode ? request.mode : 0;
        m_title = request.title && *request.title ? request.title : (m_mode == 3 ? "Save" : "Open");
        m_acceptLabel = request.acceptLabel && *request.acceptLabel
            ? request.acceptLabel
            : (m_mode == 3 ? "Save" : "Open");
        m_folder = request.folder && *request.folder ? request.folder : ".";
        m_file = request.file && *request.file ? request.file : "";
        for (unsigned i = 0; request.choices && i < request.choiceCount; ++i) {
            const reef_ui_file_chooser_choice& source = request.choices[i];
            ChoiceState choice;
            choice.id = source.id ? source.id : "";
            choice.label = source.label ? source.label : choice.id;
            choice.selected = source.selected ? source.selected : "";
            for (unsigned j = 0; j < source.optionCount; ++j) {
                choice.optionIds.emplace_back(source.optionIds && source.optionIds[j] ? source.optionIds[j] : "");
                choice.optionLabels.emplace_back(source.optionLabels && source.optionLabels[j] ? source.optionLabels[j]
                                                                                              : choice.optionIds.back());
            }
            choice.isToggle = source.optionCount == 0;
            m_choices.push_back(std::move(choice));
        }
        build();
        navigate(m_folder);
        if (!m_file.empty())
            m_nameField.setText(m_file);
    }

    [[nodiscard]] bool expandsContent(mayo::Axis) const override { return true; }

private:
    void build() {
        m_root.padding(mayo::Insets{16, 18}).spacing(10);
        addChild(m_root.node());

        auto titleLabel = mayo::Label(m_title);
        titleLabel->setTextStyle(mayo::TextStyle::Headline);
        m_root.add(titleLabel.lineLimit(1));

        auto location = mayo::HStack().spacing(8);
        location.add(mayo::Label("Location:").lineLimit(1));
        location.add(m_pathField.onChange([this](const std::string& text) { m_folder = text; })
                         .onSubmit([this](const std::string& text) { navigate(text); })
                         .fillWidth());
        m_root.add(location);

        m_root.add(mayo::ScrollView(m_list.node()).fillHeight().minHeight(160));

        auto name = mayo::HStack().spacing(8);
        name.add(mayo::Label(m_mode == 2 ? "Folder:" : "File:").lineLimit(1));
        name.add(m_nameField.onChange([this](const std::string& text) { m_file = text; })
                     .onSubmit([this](const std::string&) { accept(); })
                     .fillWidth());
        m_root.add(name);

        for (size_t i = 0; i < m_choices.size(); ++i) {
            ChoiceState& choice = m_choices[i];
            if (choice.isToggle) {
                const bool on = !choice.selected.empty() && choice.selected != "0" && choice.selected != "false";
                choice.toggle.emplace(choice.label, on);
                m_root.add(*choice.toggle);
            } else {
                int selected = 0;
                for (size_t j = 0; j < choice.optionIds.size(); ++j)
                    if (choice.optionIds[j] == choice.selected)
                        selected = static_cast<int>(j);
                choice.picker.emplace(choice.optionLabels, selected);
                auto row = mayo::HStack().spacing(8);
                row.add(mayo::Label(choice.label).lineLimit(1));
                row.add(*choice.picker);
                m_root.add(row);
            }
        }

        auto buttons = mayo::HStack().spacing(8).align(mayo::Alignment::Trailing);
        buttons.add(mayo::Spacer(0).fillWidth());
        buttons.add(mayo::Button("Cancel").onClick([this] { cancel(); }));
        buttons.add(mayo::Button(m_acceptLabel)
                        .style(mayo::ButtonStyle::Prominent)
                        .onClick([this] { accept(); }));
        m_root.add(buttons);
    }

    void navigate(const std::string& text) {
        std::error_code error;
        fs::path target = fs::absolute(fs::path(text.empty() ? "." : text), error);
        if (error || !fs::is_directory(target, error)) {
            if (!text.empty())
                return;
            target = fs::current_path();
        }
        m_folder = target.string();
        m_pathField.setText(m_folder);
        fillList(target);
    }

    void fillList(const fs::path& folder) {
        m_list.clear();
        std::error_code error;
        if (folder.has_parent_path())
            addRow("..", folder.parent_path(), true);
        std::vector<fs::directory_entry> entries;
        for (fs::directory_iterator it(folder, error), end; !error && it != end; it.increment(error))
            entries.push_back(*it);
        std::sort(entries.begin(), entries.end(), [](const fs::directory_entry& a, const fs::directory_entry& b) {
            const bool ad = a.is_directory();
            const bool bd = b.is_directory();
            if (ad != bd)
                return ad;
            return a.path().filename() < b.path().filename();
        });
        for (const auto& entry : entries)
            addRow(entry.path().filename().string(), entry.path(), entry.is_directory());
        if (m_list.node())
            m_list.node()->invalidateLayout();
        if (auto* host = this->host())
            host->requestLayout();
    }

    void addRow(const std::string& label, const fs::path& path, bool directory) {
        auto button = mayo::Button(label).style(mayo::ButtonStyle::Borderless).onClick([this, path, directory] {
            if (directory) {
                if (m_mode == 2)
                    acceptPath(path.string());
                else
                    navigate(path.string());
            } else if (m_mode == 3) {
                m_nameField.setText(path.filename().string());
                m_file = path.filename().string();
            } else {
                acceptPath(path.string());
            }
        });
        m_list.add(button);
    }

    void options(std::vector<std::string>& values) const {
        for (const ChoiceState& choice : m_choices) {
            if (choice.isToggle) {
                values.emplace_back(choice.toggle && choice.toggle->on()
                                        ? (choice.selected.empty() ? "1" : choice.selected)
                                        : "");
            } else {
                const int index = choice.picker ? choice.picker->selectedIndex() : -1;
                values.emplace_back(index >= 0 && static_cast<size_t>(index) < choice.optionIds.size()
                                        ? choice.optionIds[static_cast<size_t>(index)]
                                        : std::string());
            }
        }
    }

    void answerWith(std::vector<std::string> paths) {
        if (!m_alive || !*m_alive)
            return;
        *m_alive = false;
        std::vector<std::string> values;
        options(values);
        std::vector<const char*> pathPointers;
        for (const auto& path : paths)
            pathPointers.push_back(path.c_str());
        std::vector<const char*> optionPointers;
        for (const auto& value : values)
            optionPointers.push_back(value.empty() ? nullptr : value.c_str());
        if (m_answer)
            m_answer(m_context, pathPointers.data(), static_cast<unsigned>(pathPointers.size()), optionPointers.data());
        if (m_window)
            m_window->close();
    }

    void acceptPath(const std::string& path) { answerWith({path}); }

    void accept() {
        const fs::path chosen = fs::path(m_folder) / m_file;
        answerWith({chosen.string()});
    }

    void cancel() { answerWith({}); }

    FileAnswer m_answer = nullptr;
    void* m_context = nullptr;
    std::shared_ptr<bool> m_alive;
    mayo::Window* m_window = nullptr;
    int m_mode = 0;
    std::string m_title;
    std::string m_acceptLabel;
    std::string m_folder;
    std::string m_file;
    std::vector<ChoiceState> m_choices;
    mayo::VStack m_root;
    mayo::VStack m_list;
    mayo::TextField m_pathField;
    mayo::TextField m_nameField;
};

}  // namespace
}  // namespace mayo_host

// interface.h forward-declares this at global scope; keep the definition there
// so the exported signatures in cutefish::reef stay unambiguous.
struct reef_ui_file_chooser {
    std::shared_ptr<bool> alive = std::make_shared<bool>(true);
    mayo::Window* window = nullptr;
    std::shared_ptr<mayo_host::HostFileChooserView> view;
};

namespace cutefish::reef {

namespace {

using Answer = void (*)(void* context, const char* const* paths, unsigned count, const char* const* options);

std::vector<std::string> g_testPaths;
std::vector<std::string> g_testOptions;
bool g_hasTestAnswer = false;

void answerWithTest(Answer callback, void* context) {
    std::vector<const char*> paths;
    for (const auto& path : g_testPaths)
        paths.push_back(path.c_str());
    std::vector<const char*> values;
    for (const auto& value : g_testOptions)
        values.push_back(value.c_str());
    callback(context, paths.data(), static_cast<unsigned>(paths.size()), values.data());
}

}  // namespace

// 101
void hostTestFileChooserAnswer(const char* const* paths, unsigned count, const char* const* options, unsigned optionCount) {
    g_hasTestAnswer = true;
    g_testPaths.clear();
    for (unsigned i = 0; paths && i < count; ++i)
        if (paths[i])
            g_testPaths.emplace_back(paths[i]);
    g_testOptions.clear();
    for (unsigned i = 0; options && i < optionCount; ++i)
        if (options[i])
            g_testOptions.emplace_back(options[i]);
}

// 99
reef_ui_file_chooser* hostFileChooserOpen(reef_ui_window*, const reef_ui_file_chooser_request* request,
                                          void (*callback)(void*, const char* const*, unsigned, const char* const*),
                                          void* context) {
    auto* chooser = new reef_ui_file_chooser;
    if (g_hasTestAnswer) {
        g_hasTestAnswer = false;
        mayo::App::current().post([callback, context] { answerWithTest(callback, context); });
        return chooser;
    }
    if (!request)
        return chooser;

    mayo::WindowOptions options;
    options.title = request->title && *request->title ? request->title : "Open";
    options.width = 680;
    options.height = 560;
    options.minWidth = 480;
    options.minHeight = 380;
    auto& window = mayo::App::current().createWindow(options);
    chooser->window = &window;
    chooser->view = std::make_shared<mayo_host::HostFileChooserView>(*request, callback, context, chooser->alive, &window);
    window.setContent(chooser->view);
    window.impl().show();
    if (auto* host = chooser->view->host())
        host->setFocus(chooser->view.get(), true);
    mayo_host::wakeLoop();
    return chooser;
}

// 100
void hostFileChooserDestroy(reef_ui_file_chooser* chooser) {
    if (!chooser)
        return;
    *chooser->alive = false;
    if (chooser->window)
        chooser->window->close();
    delete chooser;
}

}  // namespace cutefish::reef
