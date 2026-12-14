#include "anvil/core/live_highlighter.hpp"
#include "anvil/platform/editor_defaults.hpp"
#include "anvil/platform/file.hpp"
#include "anvil/search/ripgrep.hpp"
#include "anvil/ui/about.hpp"
#include "anvil/ui/activity_bar.hpp"
#include "anvil/ui/main_window.hpp"
#include "anvil/ui/menu_style.hpp"
#include "anvil/ui/problems_view.hpp"
#include "anvil/ui/project_links.hpp"
#include "anvil/ui/scroll_bar.hpp"
#include "anvil/ui/seti_icons.hpp"
#include "anvil/ui/splitter.hpp"
#include "anvil/ui/suggest_widget.hpp"
#include "anvil/ui/symbol_icons.hpp"
#include "anvil/ui/watermark.hpp"

#include <QAction>
#include <QApplication>
#include <QClipboard>
#include <QContextMenuEvent>
#include <QEnterEvent>
#include <QFileDialog>
#include <QGuiApplication>
#include <QKeyEvent>
#include <QLabel>
#include <QLayout>
#include <QLineEdit>
#include <QListView>
#include <QMenu>
#include <QMenuBar>
#include <QMessageBox>
#include <QMouseEvent>
#include <QPushButton>
#include <QScrollBar>
#include <QSignalSpy>
#include <QSplitter>
#include <QSplitterHandle>
#include <QTest>
#include <QTextBlock>
#include <QTextBrowser>
#include <QTextDocument>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QUrl>
#include <QWheelEvent>
#include <chrono>
#include <fstream>
#include <functional>
#include <gtest/gtest.h>
#include <nlohmann/json.hpp>
#include <sstream>
#include <unistd.h>

using namespace anvil;
using anvil::ui::EditorGroupWidget;
using anvil::ui::MainWindow;
using anvil::ui::Part;
using anvil::ui::StatusBar;
using anvil::ui::StatusBarSide;
using anvil::ui::TabStrip;
using nlohmann::json;

namespace {

// Counts the paint events of the widget it filters.
class PaintCounter : public QObject {
public:
    int paints = 0;

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        paints += event->type() == QEvent::Paint ? 1 : 0;
        return false;
    }
};

class MainWindowTest : public ::testing::Test {
protected:
    void SetUp() override {
        scratch_ = std::filesystem::temp_directory_path() /
                   ("anvil-window-test-" + std::to_string(::getpid()));
        std::filesystem::create_directories(scratch_);
    }
    void TearDown() override {
        window_.reset();
        std::filesystem::remove_all(scratch_);
    }

    void create_window(bool with_extension_host = false, bool confirm_unsaved_changes = false) {
        ui::MainWindowOptions options;
        options.confirm_unsaved_changes = confirm_unsaved_changes;
        options.settings_file = settings_file_;
        options.keybindings_file = keybindings_file_;
        options.state_directory = state_directory_;
        options.reopen_folder = reopen_folder_;
        options.opens_files = opens_files_;
        options.empty_window = empty_window_;
        options.themes_directory = themes_directory_;
        options.executable = executable_;
        options.start_process = start_process_;
        options.open_url = open_url_;
        options.ripgrep = ripgrep_;
        options.list_files = list_files_;
        options.custom_title_bar = custom_title_bar_;
        options.workspace = workspace_;
        options.choose_folder = choose_folder_;
        options.explorer_watch = explorer_watch_;
        options.explorer_actions = explorer_actions_;
        options.logger = logger_;
        if (with_extension_host) {
            const std::filesystem::path vscode_dir = ANVIL_VSCODE_DIR;
            const std::filesystem::path node = ANVIL_NODE_EXECUTABLE;
            if (node.empty() ||
                !std::filesystem::exists(vscode_dir / "out" / "bootstrap-fork.js")) {
                GTEST_SKIP() << "needs Node.js and the transpiled VS Code checkout "
                                "(scripts/fetch-vscode.sh)";
            }
            options.extension_host = ui::ExtensionHostBridge::Config{
                node, vscode_dir, extension_dirs_, scratch_ / "host"};
        }
        window_ = std::make_unique<MainWindow>(std::move(options));
        window_->show();
        QApplication::processEvents();
        if (untitled_if_empty_ && window_->open_document_count() == 0) {
            new_untitled();
        }
        if (with_extension_host) {
            ASSERT_TRUE(window_->bridge().running());
            ASSERT_TRUE(wait_until(
                [&] { return window_->bridge().host()->state() != exthost::HostState::starting; }));
            ASSERT_EQ(window_->bridge().host()->state(), exthost::HostState::ready)
                << window_->bridge().host()->failure();
        }
    }

    // One empty group, and nothing about a document.
    void expect_no_editor() {
        EXPECT_EQ(window_->open_document_count(), 0u);
        ASSERT_EQ(window_->editor_area()->groups().size(), 1U);
        ui::EditorGroupWidget* group = window_->editor_area()->focused_group();
        EXPECT_TRUE(group->is_empty());
        EXPECT_FALSE(group->view()->isVisible());
        EXPECT_FALSE(group->tabs()->isVisible());
        EXPECT_EQ(group->tabs()->count(), 0);
        EXPECT_EQ(window_->view()->document(), nullptr);
        EXPECT_EQ(label_text("Ln "), "");
        EXPECT_FALSE(window_->isWindowModified());
    }

    void new_untitled() {
        window_->commands().execute("workbench.action.files.newUntitledFile");
        QApplication::processEvents();
    }

    std::filesystem::path write(const std::string& name, std::string_view bytes) {
        const auto path = scratch_ / name;
        EXPECT_TRUE(platform::write_file(path, bytes).has_value());
        return path;
    }

    void type(const QString& text) {
        for (const QChar c : text) {
            QKeyEvent press(QEvent::KeyPress, c.unicode(), Qt::NoModifier, QString(c));
            QApplication::sendEvent(window_->view(), &press);
        }
    }

    // The title that the palette lists first when nothing was used yet: the one that sorts first
    // of the commands it shows.
    QString first_command_title() const {
        QString first;
        for (const auto& command : window_->commands().commands()) {
            if (command.id == "setContext" || command.id == "editor.action.selectAllMatches") {
                continue;
            }
            const QString title = QString::fromStdString(command.title);
            if (first.isEmpty() || title.compare(first, Qt::CaseInsensitive) < 0) {
                first = title;
            }
        }
        return first;
    }

    // Waits for the event loop, which services the extension host, until `done` holds.
    template <class Done> bool wait_until(Done done) {
        for (int i = 0; i < 3000 && !done(); ++i) {
            QTest::qWait(10);
        }
        return done();
    }

    // Waits until the extension host that was started last has finished starting.
    bool wait_host_ready() {
        return wait_until([&] {
                   return window_->bridge().host() &&
                          window_->bridge().host()->state() != exthost::HostState::starting;
               }) &&
               window_->bridge().host()->state() == exthost::HostState::ready;
    }

    // Runs an extension command through the extension host and returns its result.
    json run(const std::string& command, const json& args = json::array()) {
        std::optional<exthost::CallResult> result;
        window_->bridge().host()->commands().execute(
            command, args.dump(), [&](exthost::CallResult r) { result = std::move(r); });
        EXPECT_TRUE(wait_until([&] { return result.has_value(); })) << "no result from " << command;
        if (!result || !result->has_value()) {
            ADD_FAILURE() << command << " failed: " << (result ? result->error() : "timed out");
            return nullptr;
        }
        const std::optional<std::string>& value = **result;
        return value ? json::parse(*value) : json(nullptr);
    }

    // The argument of `anvil.docs.fileEdit`: a list of steps, each with an `op`, a `path` and the
    // other fields given.
    static json file_edit(std::initializer_list<json> steps) {
        json list = json::array();
        for (const json& step : steps) {
            list.push_back(step);
        }
        return json::array({list});
    }
    static json step(const char* op, const std::filesystem::path& path,
                     const std::filesystem::path& to = {}, const char* text = nullptr) {
        json result = json::object();
        result["op"] = op;
        result["path"] = path.string();
        if (!to.empty()) {
            result["to"] = to.string();
        }
        if (text != nullptr) {
            result["text"] = text;
        }
        return result;
    }

    // Whether the extension host has the document, as `vscode.workspace.textDocuments` tells.
    bool extension_has_document(const core::Uri& uri) {
        const json open = run("anvil.docs.openDocuments");
        return std::ranges::find(open, json(uri.to_string())) != open.end();
    }

    QString label_text(const QString& fragment) const {
        const StatusBar& bar = window_->status_bar();
        for (const auto side : {StatusBarSide::left, StatusBarSide::right}) {
            for (const std::string& id : bar.item_ids(side)) {
                if (bar.item(id)->text.contains(fragment)) {
                    return bar.item(id)->text;
                }
            }
        }
        return {};
    }

    // Presses `button` in the next modal message box the window opens, after running `while_open`
    // with the box on screen; `prompt_shown_` tells whether one opened.
    void answer_next_prompt(QMessageBox::StandardButton button,
                            std::function<void()> while_open = {}) {
        prompt_shown_ = false;
        auto* timer = new QTimer(window_.get());
        timer->setInterval(5);
        QObject::connect(
            timer, &QTimer::timeout, timer,
            [this, timer, button, while_open = std::move(while_open)] {
                if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                    prompt_shown_ = true;
                    timer->deleteLater();
                    if (while_open) {
                        while_open();
                    }
                    box->button(button)->click();
                }
            });
        timer->start();
    }

    void send_mouse(QEvent::Type type, const QPoint& position, Qt::MouseButton button,
                    Qt::MouseButtons buttons) {
        TabStrip* strip = window_->tab_strip();
        QMouseEvent event(type, position, strip->mapToGlobal(position), button, buttons, {});
        QApplication::sendEvent(strip, &event);
    }

    // What the user does with the mouse on the tab strip.
    void click_tab(int index) {
        const QPoint at = window_->tab_strip()->tab_rect(index).center() - QPoint(10, 0);
        send_mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        send_mouse(QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
    }
    void click_close_button(int index) {
        const QPoint at = window_->tab_strip()->close_button_rect(index).center();
        send_mouse(QEvent::MouseButtonPress, at, Qt::LeftButton, Qt::LeftButton);
        send_mouse(QEvent::MouseButtonRelease, at, Qt::LeftButton, Qt::NoButton);
    }
    void drag_tab(int from, int to) {
        window_->show();
        QApplication::processEvents();
        TabStrip* strip = window_->tab_strip();
        const QPoint start = strip->tab_rect(from).center() - QPoint(10, 0);
        const int direction = to > from ? 1 : -1;
        send_mouse(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        send_mouse(QEvent::MouseMove, start + QPoint(direction * 12, 0), Qt::NoButton,
                   Qt::LeftButton);
        const int target = strip->tab_rect(to).center().x() + (direction > 0 ? 5 : -20);
        send_mouse(QEvent::MouseMove, QPoint(target, start.y()), Qt::NoButton, Qt::LeftButton);
        send_mouse(QEvent::MouseButtonRelease, QPoint(target, start.y()), Qt::LeftButton,
                   Qt::NoButton);
    }

    // Chooses an item of the context menu of a tab, as the user does with a right click.
    void choose_from_tab_menu(int index, const QString& text) {
        const auto menu = window_->tab_strip()->build_context_menu(index);
        for (QAction* action : menu->actions()) {
            if (action->property("anvil.title").toString() == text || action->text() == text) {
                ASSERT_TRUE(action->isEnabled()) << text.toStdString();
                action->trigger();
                return;
            }
        }
        ADD_FAILURE() << "no menu item " << text.toStdString();
    }

    static QAction* find_command_action(QMenu* menu, const std::string& command) {
        for (QAction* action : menu->actions()) {
            if (action->data().toString().toStdString() == command) {
                return action;
            }
            if (action->menu()) {
                if (QAction* found = find_command_action(action->menu(), command)) {
                    return found;
                }
            }
        }
        return nullptr;
    }

    // Opens the menus as the user does, which fills them, and finds the item that runs `command`.
    // Opening a menu again replaces its items, so the result is good until the next call.
    QAction* menu_action(const std::string& command) {
        for (QAction* top : window_->menu_bar()->actions()) {
            if (QMenu* menu = top->menu()) {
                emit menu->aboutToShow();
                if (QAction* found = find_command_action(menu, command)) {
                    return found;
                }
            }
        }
        return nullptr;
    }

    std::vector<QString> tab_titles() const {
        std::vector<QString> titles;
        for (int i = 0; i < window_->tab_strip()->count(); ++i) {
            titles.push_back(window_->tab_strip()->tab(i).title);
        }
        return titles;
    }

    std::string current_text() const {
        return window_->current_document()->text().to_string();
    }

    std::filesystem::path scratch_;
    std::optional<core::Workspace> workspace_;
    std::function<std::optional<std::filesystem::path>()> choose_folder_;
    std::optional<ui::DirectoryWatchFactory> explorer_watch_;
    std::optional<ui::ExplorerActions> explorer_actions_;
    std::shared_ptr<core::RecordingLogger> logger_ = std::make_shared<core::RecordingLogger>();
    std::filesystem::path settings_file_;
    std::filesystem::path keybindings_file_;
    std::optional<std::filesystem::path> ripgrep_;
    std::function<ui::FileSourceFactory(const std::filesystem::path&,
                                        const core::FileSearchOptions&)>
        list_files_;
    std::filesystem::path state_directory_;
    bool reopen_folder_ = false;
    bool opens_files_ = false;
    bool empty_window_ = false;
    // Most tests need an editor to work in; those about a window without one turn this off.
    bool untitled_if_empty_ = true;
    // The tests keep the system frame except those about the title bar.
    bool custom_title_bar_ = false;
    std::vector<std::filesystem::path> extension_dirs_ = {ANVIL_DOCUMENTS_EXTENSION};
    // Unset: the themes that ship with the editor.
    std::optional<std::filesystem::path> themes_directory_;
    std::filesystem::path executable_;
    std::function<std::expected<std::int64_t, Error>(const platform::ProcessSpec&)> start_process_;
    // What the Help menu opens in the browser: nothing is opened for real in the tests.
    std::vector<QUrl> opened_urls_;
    bool open_url_works_ = true;
    std::function<bool(const QUrl&)> open_url_ = [this](const QUrl& url) {
        opened_urls_.push_back(url);
        return open_url_works_;
    };
    std::unique_ptr<MainWindow> window_;
    bool prompt_shown_ = false;
};

} // namespace

TEST_F(MainWindowTest, StartsWithAnEmptyEditorArea) {
    untitled_if_empty_ = false;
    create_window();
    expect_no_editor();
    EXPECT_EQ(window_->windowTitle(), "Anvil");
    EXPECT_EQ(label_text("Extension host"), "Extension host: off");
    EXPECT_EQ(QApplication::focusWidget(), window_->editor_area()->focused_group());
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/empty_editor_area.png");
    }

    new_untitled();
    EXPECT_EQ(window_->current_uri().path, "Untitled-1");
    EXPECT_TRUE(window_->windowTitle().contains("Untitled-1"));
    EXPECT_EQ(label_text("Ln "), "Ln 1, Col 1");
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(MainWindowTest, TheFocusGoesBackFromTheExplorerToAnEmptyGroup) {
    untitled_if_empty_ = false;
    create_window();
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    const auto to_explorer = [this] {
        window_->commands().execute("workbench.view.explorer");
        ASSERT_NE(QApplication::focusWidget(), window_->editor_area()->focused_group());
    };
    for (const char* command : {"workbench.view.explorer", "workbench.action.toggleCenteredLayout",
                                "workbench.action.toggleZenMode"}) {
        to_explorer();
        window_->commands().execute(command);
        QApplication::processEvents();
        EXPECT_EQ(QApplication::focusWidget(), window_->editor_area()->focused_group()) << command;
    }

    // Leaving Zen Mode with nothing focused gives the focus to the group too.
    QApplication::focusWidget()->clearFocus();
    ASSERT_EQ(QApplication::focusWidget(), nullptr);
    window_->commands().execute("workbench.action.toggleZenMode");
    QApplication::processEvents();
    EXPECT_EQ(QApplication::focusWidget(), window_->editor_area()->focused_group());
}

TEST_F(MainWindowTest, ADoubleClickOnAnEmptyGroupOpensAnUntitledDocument) {
    untitled_if_empty_ = false;
    create_window();
    ui::EditorGroupWidget* group = window_->editor_area()->focused_group();

    QTest::mouseDClick(group, Qt::RightButton);
    expect_no_editor();

    QTest::mouseDClick(group, Qt::LeftButton);
    QApplication::processEvents();
    ASSERT_EQ(window_->open_document_count(), 1u);
    EXPECT_EQ(window_->current_uri().scheme, "untitled");
    EXPECT_EQ(QApplication::focusWidget(), window_->view());

    // A group with an editor is not asked for another one.
    QTest::mouseDClick(group, Qt::LeftButton);
    QApplication::processEvents();
    EXPECT_EQ(window_->open_document_count(), 1u);
}

TEST_F(MainWindowTest, ADoubleClickOpensTheDocumentInTheGroupThatWasClicked) {
    create_window();
    window_->commands().execute("workbench.action.splitEditorRight");
    const auto ids = window_->editor_layout().group_ids();
    window_->commands().execute("workbench.action.focusPreviousGroup");
    ASSERT_EQ(window_->editor_layout().focused(), ids[0]);

    QTest::mouseDClick(window_->editor_area()->group(ids[1]), Qt::LeftButton);
    QApplication::processEvents();
    EXPECT_EQ(window_->editor_layout().focused(), ids[1]);
    EXPECT_EQ(window_->editor_layout().group(ids[0])->tabs.size(), 1U);
    EXPECT_EQ(window_->editor_layout().group(ids[1])->tabs.size(), 1U);
}

TEST_F(MainWindowTest, CommandsThatNeedAnEditorDoNothingWithoutOneAndAreOffInTheMenu) {
    untitled_if_empty_ = false;
    create_window();
    for (const char* id :
         {"workbench.action.files.save", "workbench.action.files.saveAs",
          "workbench.action.closeActiveEditor", "undo", "redo", "editor.action.clipboardCutAction",
          "editor.action.clipboardCopyAction", "editor.action.clipboardPasteAction", "actions.find",
          "editor.action.startFindReplaceAction", "editor.action.commentLine",
          "editor.action.blockComment", "editor.action.selectAll",
          "editor.action.copyLinesDownAction", "editor.action.insertCursorBelow",
          "editor.action.smartSelect.expand"}) {
        QAction* action = menu_action(id);
        ASSERT_NE(action, nullptr) << id;
        EXPECT_FALSE(action->isEnabled()) << id;
    }
    for (const char* id :
         {"workbench.action.files.newUntitledFile", "workbench.action.files.openFile",
          "workbench.action.files.openFolder", "workbench.action.showCommands",
          "workbench.action.quickOpen", "workbench.action.toggleSidebarVisibility"}) {
        QAction* action = menu_action(id);
        ASSERT_NE(action, nullptr) << id;
        EXPECT_TRUE(action->isEnabled()) << id;
    }

    // A dialog would block the test.
    bool dialog = false;
    QTimer::singleShot(100, window_.get(), [&dialog] {
        if (QWidget* modal = QApplication::activeModalWidget()) {
            dialog = true;
            modal->close();
        }
    });
    for (const auto& command : window_->commands().commands()) {
        if (command.id.starts_with("editor.") || command.id.starts_with("cursor") ||
            command.id == "workbench.action.files.saveAs" ||
            command.id == "workbench.action.files.save" || command.id == "undo" ||
            command.id == "tab") {
            window_->commands().execute(command.id);
        }
    }
    QTest::qWait(200);
    EXPECT_FALSE(dialog);
    expect_no_editor();

    new_untitled();
    EXPECT_TRUE(menu_action("workbench.action.files.save")->isEnabled());
    EXPECT_TRUE(menu_action("undo")->isEnabled());
}

TEST_F(MainWindowTest, OpensAFileAndShowsItsText) {
    create_window();
    const auto path = write("notes.txt", "first\nsecond");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    EXPECT_EQ(current_text(), "first\nsecond");
    EXPECT_TRUE(window_->windowTitle().contains("notes.txt"));
    EXPECT_FALSE(window_->isWindowModified());
    EXPECT_EQ(window_->view()->document(), window_->current_document());
}

TEST_F(MainWindowTest, TypingMarksTheWindowModifiedAndSaveWritesTheFile) {
    create_window();
    const auto path = write("a.txt", "abc");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("X");
    EXPECT_TRUE(window_->isWindowModified());
    EXPECT_EQ(label_text("Ln "), "Ln 1, Col 2");

    ASSERT_TRUE(window_->save());
    EXPECT_FALSE(window_->isWindowModified());
    EXPECT_EQ(*platform::read_file(path), "Xabc");
}

class AutoSaveTest : public MainWindowTest {
protected:
    // A window with the settings, showing a file that holds "abc" and has the focus.
    void open_with(std::string_view settings, bool confirm_unsaved_changes = false) {
        settings_file_ = write("settings.json", settings);
        create_window(false, confirm_unsaved_changes);
        path_ = write("a.txt", "abc");
        ASSERT_TRUE(window_->open_file(QString::fromStdString(path_.string())));
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        QApplication::processEvents();
    }
    std::string on_disk() const {
        return *platform::read_file(path_);
    }
    void close_editor() {
        window_->commands().execute("workbench.action.closeActiveEditor");
    }
    bool has_tab(const char* title) const {
        return std::ranges::contains(tab_titles(), QString::fromUtf8(title));
    }
    // Moves the focus to a widget of the window that is not an editor.
    QLineEdit* focus_another_widget() {
        auto* edit = new QLineEdit(window_.get());
        edit->show();
        edit->setFocus();
        QApplication::processEvents();
        return edit;
    }
    // Makes another window the active one, which the window under test is told about.
    void deactivate_window() {
        other_ = std::make_unique<QWidget>();
        other_->show();
        other_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(other_.get()));
        QApplication::processEvents();
    }

    std::filesystem::path path_;
    std::unique_ptr<QWidget> other_;
};

// The modes that save when the focus leaves, which a question about unsaved changes makes it do.
class AutoSaveOnLeavingTest : public AutoSaveTest, public testing::WithParamInterface<const char*> {
protected:
    void SetUp() override {
        AutoSaveTest::SetUp();
        open_with(std::string(R"j({"files.autoSave": ")j") + GetParam() + R"j("})j", true);
        type("X");
    }
};

INSTANTIATE_TEST_SUITE_P(Modes, AutoSaveOnLeavingTest,
                         testing::Values("onFocusChange", "onWindowChange"));

TEST_P(AutoSaveOnLeavingTest, ClosingATabSavesWithoutAsking) {
    answer_next_prompt(QMessageBox::Discard);
    close_editor();
    EXPECT_FALSE(has_tab("a.txt"));
    EXPECT_FALSE(prompt_shown_);
    EXPECT_EQ(on_disk(), "Xabc");
}

TEST_P(AutoSaveOnLeavingTest, ClosingTheWindowSavesWithoutAsking) {
    answer_next_prompt(QMessageBox::Cancel);
    EXPECT_TRUE(window_->close());
    EXPECT_FALSE(prompt_shown_);
    EXPECT_EQ(on_disk(), "Xabc");
}

TEST_P(AutoSaveOnLeavingTest, OpeningAFolderSavesWithoutAsking) {
    std::filesystem::create_directories(scratch_ / "folder");
    answer_next_prompt(QMessageBox::Cancel);
    EXPECT_TRUE(window_->open_folder(scratch_ / "folder"));
    EXPECT_FALSE(prompt_shown_);
    EXPECT_EQ(on_disk(), "Xabc");
}

TEST_P(AutoSaveOnLeavingTest, AFileThatCannotBeSavedIsAskedAboutAndDiscardIsKept) {
    // No automatic save writes over a file that changed outside the editor.
    ASSERT_TRUE(platform::write_file(path_, "newer").has_value());
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path_.string())));
    // The file can be saved again, and the window is left again, while the question is open.
    answer_next_prompt(QMessageBox::Discard, [&] {
        ASSERT_TRUE(platform::write_file(path_, "abc").has_value());
        QEvent left(QEvent::ActivationChange);
        QApplication::sendEvent(window_.get(), &left);
    });
    close_editor();
    EXPECT_FALSE(has_tab("a.txt"));
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(on_disk(), "abc");
}

TEST_F(AutoSaveTest, ASaveAfterDelayDoesNotWriteWhileTheQuestionIsOpen) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 300})j", true);
    type("X");
    answer_next_prompt(QMessageBox::Discard, [&] {
        QTest::qWait(600);
        EXPECT_EQ(on_disk(), "abc");
    });
    close_editor();
    EXPECT_FALSE(has_tab("a.txt"));
    EXPECT_TRUE(prompt_shown_);
    QTest::qWait(600);
    EXPECT_EQ(on_disk(), "abc");
}

TEST_F(AutoSaveTest, CancellingTheQuestionLetsTheSaveAfterDelayHappen) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 200})j", true);
    std::filesystem::create_directories(scratch_ / "folder");
    const std::vector<std::pair<const char*, std::function<void()>>> closes = {
        {"a tab",
         [&] {
             close_editor();
             EXPECT_TRUE(has_tab("a.txt"));
         }},
        {"the window", [&] { EXPECT_FALSE(window_->close()); }},
        {"for a folder", [&] { EXPECT_FALSE(window_->open_folder(scratch_ / "folder")); }},
    };
    for (const auto& [what, close] : closes) {
        const std::string before = on_disk();
        type("X");
        // A file that changed outside the editor cannot be saved, so every kind of close asks.
        ASSERT_TRUE(platform::write_file(path_, "newer").has_value());
        answer_next_prompt(QMessageBox::Cancel, [&] {
            ASSERT_TRUE(platform::write_file(path_, before).has_value());
            QTest::qWait(400);
            EXPECT_EQ(on_disk(), before) << what;
        });
        close();
        EXPECT_TRUE(prompt_shown_) << what;
        EXPECT_TRUE(wait_until([&] { return on_disk() != before; })) << what;
    }
}

TEST_F(AutoSaveTest, CancellingCloseFolderLetsTheSaveAfterDelayHappen) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 200})j", true);
    std::filesystem::create_directories(scratch_ / "folder");
    ASSERT_TRUE(window_->open_folder(scratch_ / "folder"));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path_.string())));
    type("X");
    ASSERT_TRUE(platform::write_file(path_, "newer").has_value());
    answer_next_prompt(QMessageBox::Cancel, [&] {
        ASSERT_TRUE(platform::write_file(path_, "abc").has_value());
        QTest::qWait(400);
    });
    window_->close_folder();
    EXPECT_TRUE(prompt_shown_);
    EXPECT_TRUE(wait_until([&] { return on_disk() == "Xabc"; }));
}

TEST_F(AutoSaveTest, ADiscardedDocumentIsNotSavedWhileTheNextQuestionIsOpenNorAfter) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 500})j", true);
    const auto second = write("b.txt", "def");
    type("X");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(second.string())));
    type("Y");
    // Neither file can be saved when the window closes, and each can by the time it is discarded.
    ASSERT_TRUE(platform::write_file(path_, "newer").has_value());
    ASSERT_TRUE(platform::write_file(second, "newer").has_value());
    answer_next_prompt(QMessageBox::Discard, [&] {
        ASSERT_TRUE(platform::write_file(path_, "abc").has_value());
        answer_next_prompt(QMessageBox::Discard, [&] {
            QTest::qWait(800);
            EXPECT_EQ(on_disk(), "abc");
            ASSERT_TRUE(platform::write_file(second, "def").has_value());
        });
    });
    EXPECT_TRUE(window_->close());
    EXPECT_TRUE(prompt_shown_);
    QTest::qWait(800);
    EXPECT_EQ(on_disk(), "abc");
    EXPECT_EQ(*platform::read_file(second), "def");
}

TEST_F(AutoSaveTest, WhatOneOfSeveralClosesAskedAboutIsHeldUntilTheLast) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 500})j", true);
    // a.txt is shown by both groups: the first one gets it back as the editor closed last.
    close_editor();
    window_->commands().execute("workbench.action.splitEditorRight");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path_.string())));
    window_->commands().execute("workbench.action.reopenClosedEditor");
    window_->commands().execute("workbench.action.focusNextGroup");
    ASSERT_EQ(tab_titles(), (std::vector<QString>{"a.txt"}));
    type("X");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "def").string())));
    type("Y");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "ghi").string())));
    answer_next_prompt(QMessageBox::Discard, [&] {
        answer_next_prompt(QMessageBox::Cancel, [&] {
            QTest::qWait(800);
            EXPECT_EQ(on_disk(), "abc");
        });
    });
    choose_from_tab_menu(2, "Close Others");
    EXPECT_TRUE(prompt_shown_);
    EXPECT_FALSE(has_tab("a.txt"));
    EXPECT_TRUE(wait_until([&] { return on_disk() == "Xabc"; }));
}

TEST_F(AutoSaveTest, ClosingTheWindowOrAFolderSavesWithoutAskingBeforeTheDelayIsOver) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 60000})j", true);
    std::filesystem::create_directories(scratch_ / "folder");
    const auto open_and_type = [&](const char* text) {
        ASSERT_TRUE(window_->open_file(QString::fromStdString(path_.string())));
        type(text);
        answer_next_prompt(QMessageBox::Cancel);
    };

    ASSERT_NO_FATAL_FAILURE(open_and_type("X"));
    EXPECT_TRUE(window_->open_folder(scratch_ / "folder"));
    EXPECT_FALSE(prompt_shown_);
    EXPECT_EQ(on_disk(), "Xabc");

    ASSERT_NO_FATAL_FAILURE(open_and_type("Y"));
    window_->close_folder();
    EXPECT_FALSE(prompt_shown_);
    EXPECT_EQ(on_disk(), "YXabc");

    ASSERT_NO_FATAL_FAILURE(open_and_type("Z"));
    EXPECT_TRUE(window_->close());
    EXPECT_FALSE(prompt_shown_);
    EXPECT_EQ(on_disk(), "ZYXabc");
}

TEST_F(AutoSaveTest, ClosingTheWindowAsksAboutAnUntitledDocumentAndSavesTheFiles) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 60000})j", true);
    type("X");
    window_->commands().execute("workbench.action.files.newUntitledFile");
    type("U");
    answer_next_prompt(QMessageBox::Cancel);
    EXPECT_FALSE(window_->close());
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(on_disk(), "Xabc");
}

TEST_F(AutoSaveTest, ClosingAGroupBeforeTheDelayIsOverAsks) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 60000})j", true);
    window_->commands().execute("workbench.action.splitEditorRight");
    const auto second = write("b.txt", "def");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(second.string())));
    type("Y");
    answer_next_prompt(QMessageBox::Discard);
    window_->commands().execute("workbench.action.closeGroup");
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(*platform::read_file(second), "def");
}

TEST_F(AutoSaveTest, ClosingTheWindowWithAutoSaveOffAsksAndDiscardKeepsTheFile) {
    open_with("{}", true);
    type("X");
    answer_next_prompt(QMessageBox::Discard);
    EXPECT_TRUE(window_->close());
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(on_disk(), "abc");
}

TEST_F(AutoSaveTest, NothingIsSavedByItselfWhileAutoSaveIsOff) {
    open_with(R"j({"files.autoSaveDelay": 20})j");
    type("X");
    QTest::qWait(150);
    focus_another_widget();
    ASSERT_NO_FATAL_FAILURE(deactivate_window());
    EXPECT_EQ(on_disk(), "abc");
    EXPECT_TRUE(window_->isWindowModified());
}

TEST_F(AutoSaveTest, AfterDelaySavesTheDocumentThatLongAfterItsLastChange) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 50})j");
    type("X");
    EXPECT_EQ(on_disk(), "abc") << "not at once";
    EXPECT_TRUE(wait_until([&] { return on_disk() == "Xabc"; }));
    EXPECT_FALSE(window_->isWindowModified());
}

TEST_F(AutoSaveTest, EachChangePushesTheSaveAfterDelayOut) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 400})j");
    type("X");
    QTest::qWait(250);
    type("Y");
    QTest::qWait(250);
    EXPECT_EQ(on_disk(), "abc") << "500 ms after the first change, 250 ms after the second";
    EXPECT_TRUE(wait_until([&] { return on_disk() == "XYabc"; }));
}

TEST_F(AutoSaveTest, AnUntitledDocumentIsNeverSavedAutomatically) {
    settings_file_ = write("settings.json", R"j({"files.autoSave": "afterDelay",
                                                "files.autoSaveDelay": 20})j");
    create_window();
    window_->commands().execute("workbench.action.files.newUntitledFile");
    type("X");
    QTest::qWait(150);
    EXPECT_TRUE(window_->isWindowModified());
    EXPECT_EQ(window_->current_document()->text().to_string(), "X");
}

TEST_F(AutoSaveTest, ADocumentClosedBeforeItsSaveIsNotWritten) {
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 50})j");
    type("X");
    window_->commands().execute("workbench.action.closeActiveEditor");
    QTest::qWait(200);
    EXPECT_EQ(on_disk(), "abc");
}

TEST_F(AutoSaveTest, AFailedSaveIsShownInTheStatusBarAndLeavesTheChangesUnsaved) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root can write to a read-only directory";
    }
    open_with(R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 20})j");
    std::filesystem::permissions(path_, std::filesystem::perms::owner_read);
    std::filesystem::permissions(scratch_, std::filesystem::perms::owner_read |
                                               std::filesystem::perms::owner_exec);
    type("X");
    EXPECT_TRUE(
        wait_until([&] { return window_->status_bar().message().startsWith("Auto save failed"); }));
    EXPECT_TRUE(window_->isWindowModified());
    std::filesystem::permissions(scratch_, std::filesystem::perms::owner_all);
}

TEST_F(AutoSaveTest, OnFocusChangeSavesWhenTheEditorLosesTheFocus) {
    open_with(R"j({"files.autoSave": "onFocusChange"})j");
    type("X");
    QTest::qWait(150);
    EXPECT_EQ(on_disk(), "abc") << "typing does not save";
    focus_another_widget();
    EXPECT_EQ(on_disk(), "Xabc");
    EXPECT_FALSE(window_->isWindowModified());
}

TEST_F(AutoSaveTest, OnFocusChangeSavesTheDocumentThatAnotherTabReplaces) {
    open_with(R"j({"files.autoSave": "onFocusChange"})j");
    type("X");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "b").string())));
    EXPECT_EQ(on_disk(), "Xabc");
}

TEST_F(AutoSaveTest, OnFocusChangeSavesWhenTheWindowLosesTheFocusToo) {
    open_with(R"j({"files.autoSave": "onFocusChange"})j");
    type("X");
    ASSERT_NO_FATAL_FAILURE(deactivate_window());
    EXPECT_EQ(on_disk(), "Xabc");
}

TEST_F(AutoSaveTest, TheFindBarOfTheGroupIsPartOfTheEditor) {
    open_with(R"j({"files.autoSave": "onFocusChange"})j");
    type("X");
    window_->commands().execute("actions.find");
    QApplication::processEvents();
    ASSERT_NE(window_->view(), QApplication::focusWidget());
    EXPECT_EQ(on_disk(), "abc");
}

TEST_F(AutoSaveTest, OnWindowChangeSavesOnlyWhenTheWindowLosesTheFocus) {
    open_with(R"j({"files.autoSave": "onWindowChange"})j");
    type("X");
    focus_another_widget();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "b").string())));
    EXPECT_EQ(on_disk(), "abc");
    window_->open_file(QString::fromStdString(path_.string()));
    ASSERT_NO_FATAL_FAILURE(deactivate_window());
    EXPECT_EQ(on_disk(), "Xabc");
}

TEST_F(AutoSaveTest, TurningAutoSaveOnSavesTheDocumentsWithUnsavedChanges) {
    open_with("{}");
    type("X");
    ASSERT_EQ(on_disk(), "abc");
    window_->change_setting("files.autoSave", "onWindowChange");
    EXPECT_EQ(on_disk(), "Xabc");
}

TEST_F(AutoSaveTest, TheToggleCommandSwitchesBetweenOffAndAfterDelay) {
    open_with(R"j({"files.autoSave": "off"})j");
    window_->commands().execute("workbench.action.toggleAutoSave");
    EXPECT_EQ(window_->settings().editor().auto_save, core::AutoSave::after_delay);
    EXPECT_NE(platform::read_file(settings_file_)->find("\"afterDelay\""), std::string::npos);
    window_->commands().execute("workbench.action.toggleAutoSave");
    EXPECT_EQ(window_->settings().editor().auto_save, core::AutoSave::off);
}

TEST_F(AutoSaveTest, TheToggleCommandTurnsEveryOtherModeOff) {
    for (const char* mode : {"afterDelay", "onFocusChange", "onWindowChange"}) {
        settings_file_ =
            write("settings.json", std::string(R"j({"files.autoSave": ")j") + mode + R"j("})j");
        create_window();
        ASSERT_NE(window_->settings().editor().auto_save, core::AutoSave::off) << mode;
        window_->commands().execute("workbench.action.toggleAutoSave");
        EXPECT_EQ(window_->settings().editor().auto_save, core::AutoSave::off) << mode;
    }
}

class SaveParticipantsTest : public AutoSaveTest {
protected:
    static constexpr const char* trims_ = R"j("files.trimTrailingWhitespace": true,
        "files.insertFinalNewline": true, "files.trimFinalNewlines": true)j";
    void open_trimming(const std::string& more = {}) {
        open_with("{" + std::string(trims_) + (more.empty() ? "" : ", " + more) + "}");
    }
    // Makes `content` the text, as the user's change, with the caret at `offset`.
    void put(const std::string& content, std::size_t offset) {
        window_->view()->replace_ranges({{0, window_->current_document()->text().size(), content}},
                                        core::Selection::caret(offset));
    }
    std::string text() const {
        return window_->current_document()->text().to_string();
    }
    core::Selection caret() const {
        return window_->current_document()->selections().primary();
    }
    bool written(const std::string& expected) {
        return wait_until([&] { return on_disk() == expected; });
    }
};

TEST_F(SaveParticipantsTest, SaveTrimsAsOneStepAndLeavesTheCaretOnItsLine) {
    open_trimming();
    put("a  \nb  abc  \n\n", 3);
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(on_disk(), "a\nb  abc\n");
    EXPECT_EQ(text(), on_disk());
    EXPECT_FALSE(window_->isWindowModified());
    EXPECT_EQ(caret(), core::Selection::caret(1));
    window_->commands().execute("undo");
    EXPECT_EQ(text(), "a  \nb  abc  \n\n");
    EXPECT_TRUE(window_->isWindowModified());
}

TEST_F(SaveParticipantsTest, SaveTrimsAFileThatHasNoUnsavedChanges) {
    open_trimming();
    ASSERT_TRUE(platform::write_file(path_, "a  \n").has_value());
    ASSERT_TRUE(wait_until([&] { return text() == "a  \n"; }));
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(on_disk(), "a\n");
}

TEST_F(SaveParticipantsTest, WithoutTheSettingsASaveWritesTheTextAsItIs) {
    open_with("{}");
    put("a  \nb  \n\n", 0);
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(on_disk(), "a  \nb  \n\n");
}

TEST_F(SaveParticipantsTest, SaveAllAndSaveAsTrimToo) {
    open_trimming();
    put("a  \nb", 0);
    ASSERT_TRUE(window_->save_all());
    EXPECT_EQ(on_disk(), "a\nb\n");
    put("c  ", 0);
    const auto other = path_.parent_path() / "other.txt";
    ASSERT_TRUE(window_->save_as(QString::fromStdString(other.string())));
    EXPECT_EQ(*platform::read_file(other), "c\n");
    EXPECT_EQ(text(), "c\n");
}

TEST_F(SaveParticipantsTest, ASaveAfterADelayLeavesTheLineOfTheCaretAsItIsUpToTheCaret) {
    open_trimming(R"j("files.autoSave": "afterDelay", "files.autoSaveDelay": 50)j");
    // The caret is after two of the four blanks of the second line.
    put("x  \ny    \n\n\n", 7);
    EXPECT_TRUE(written("x\ny  \n")) << on_disk();
    EXPECT_EQ(caret(), core::Selection::caret(5));
    // With the caret on the last line, the empty lines above it stay.
    put("x  \ny\n\n\n", 8);
    EXPECT_TRUE(written("x\ny\n\n\n")) << on_disk();
}

TEST_F(SaveParticipantsTest, ASaveAfterADelayTrimsADocumentThatNoEditorShowsWhollyToo) {
    open_trimming(R"j("files.autoSave": "afterDelay", "files.autoSaveDelay": 200)j");
    put("a  \nb  ", 7);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "b").string())));
    EXPECT_TRUE(written("a\nb\n")) << on_disk();
}

TEST_F(SaveParticipantsTest, ASaveThatIsAskedForTrimsTheLineOfTheCaretWhileAutoSaveIsOn) {
    open_trimming(R"j("files.autoSave": "afterDelay", "files.autoSaveDelay": 60000)j");
    put("abc  ", 5);
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(on_disk(), "abc\n");
}

TEST_F(SaveParticipantsTest, SavesThatComeWithTurningAwayTrimTheLineOfTheCaret) {
    open_trimming(R"j("files.autoSave": "onFocusChange")j");
    put("abc  ", 5);
    focus_another_widget();
    EXPECT_EQ(on_disk(), "abc\n");
    window_->view()->setFocus();
    put("de\t", 3);
    ASSERT_NO_FATAL_FAILURE(deactivate_window());
    EXPECT_EQ(on_disk(), "de\n");
}

TEST_F(SaveParticipantsTest, ASaveAfterADelayWaitsAfterAnUndo) {
    open_trimming(R"j("files.autoSave": "afterDelay", "files.autoSaveDelay": 10)j");
    window_->view()->select_range(core::Selection::caret(0));
    type("X");
    ASSERT_TRUE(written("Xabc\n")) << on_disk();
    // Takes back what the save did, and then the typing.
    window_->commands().execute("undo");
    QTest::qWait(200);
    EXPECT_EQ(on_disk(), "Xabc\n");
    EXPECT_TRUE(window_->isWindowModified());
    window_->commands().execute("undo");
    EXPECT_EQ(text(), "abc");
    EXPECT_TRUE(written("abc\n")) << on_disk();
}

TEST_F(SaveParticipantsTest, RevertingAChangedFileDoesNotTrimIt) {
    open_trimming();
    type("X");
    ASSERT_TRUE(platform::write_file(path_, "from outside  ").has_value());
    QTimer::singleShot(0, window_.get(), [] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        ASSERT_NE(box, nullptr);
        for (QAbstractButton* button : box->buttons()) {
            if (button->text().remove('&') == "Revert") {
                button->click();
            }
        }
    });
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(on_disk(), "from outside  ");
}

class SaveAllTest : public MainWindowTest {
protected:
    // Answers the next file dialog the window opens: with `chosen` when it is set, and by
    // cancelling when not, after running `while_open` once with the dialog on screen. `selectFile`
    // leaves the name field alone while it has the keyboard focus, which depends on timing, so the
    // name is put in the field itself, and the answer is repeated until the dialog is gone.
    void answer_next_save_dialog(std::optional<std::filesystem::path> chosen,
                                 std::function<void()> while_open = {}) {
        dialog_shown_ = false;
        auto* timer = new QTimer(window_.get());
        timer->setInterval(5);
        QObject::connect(
            timer, &QTimer::timeout, timer,
            [this, timer, chosen = std::move(chosen), while_open = std::move(while_open)] {
                auto* dialog = qobject_cast<QFileDialog*>(QApplication::activeModalWidget());
                if (!dialog) {
                    if (dialog_shown_) {
                        timer->deleteLater();
                    }
                    return;
                }
                if (!dialog_shown_) {
                    dialog_shown_ = true;
                    if (while_open) {
                        while_open();
                    }
                }
                if (chosen) {
                    const QString path = QString::fromStdString(chosen->string());
                    dialog->selectFile(path);
                    if (auto* name = dialog->findChild<QLineEdit*>("fileNameEdit")) {
                        name->setText(path);
                    }
                    QMetaObject::invokeMethod(dialog, "accept");
                } else {
                    dialog->reject();
                }
            });
        timer->start();
    }

    std::string on_disk(const std::filesystem::path& path) const {
        return *platform::read_file(path);
    }
    // Opens the file and types at the start of it.
    void edit(const std::filesystem::path& path, const QString& typed) {
        ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
        type(typed);
    }

    bool dialog_shown_ = false;
};

TEST_F(SaveAllTest, WritesEveryDocumentWithUnsavedChangesAndNoOther) {
    create_window();
    const auto a = write("a.txt", "A");
    const auto b = write("b.txt", "B");
    const auto c = write("c.txt", "C");
    ASSERT_NO_FATAL_FAILURE(edit(a, "1"));
    ASSERT_NO_FATAL_FAILURE(edit(b, "2"));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(c.string())));
    ASSERT_TRUE(window_->save_all());
    EXPECT_EQ(on_disk(a), "1A");
    EXPECT_EQ(on_disk(b), "2B");
    EXPECT_EQ(on_disk(c), "C");
    EXPECT_FALSE(window_->isWindowModified());
}

TEST_F(SaveAllTest, AsksForAnUntitledDocumentsNameWhenItsTurnComes) {
    create_window();
    const auto a = write("a.txt", "A");
    type("U");
    ASSERT_NO_FATAL_FAILURE(edit(a, "1"));
    const auto named = scratch_ / "named.txt";
    answer_next_save_dialog(named, [&] {
        EXPECT_EQ(on_disk(a), "A") << "the untitled document comes first in the tabs";
    });
    EXPECT_TRUE(window_->save_all());
    EXPECT_TRUE(dialog_shown_);
    EXPECT_EQ(on_disk(named), "U");
    EXPECT_EQ(on_disk(a), "1A");
}

TEST_F(SaveAllTest, StopsWhenTheUserCancelsTheQuestion) {
    create_window();
    const auto a = write("a.txt", "A");
    const auto b = write("b.txt", "B");
    ASSERT_NO_FATAL_FAILURE(edit(a, "1"));
    window_->commands().execute("workbench.action.files.newUntitledFile");
    type("U");
    ASSERT_NO_FATAL_FAILURE(edit(b, "2"));
    answer_next_save_dialog(std::nullopt);
    EXPECT_FALSE(window_->save_all());
    EXPECT_TRUE(dialog_shown_);
    EXPECT_EQ(on_disk(a), "1A") << "before the untitled document";
    EXPECT_EQ(on_disk(b), "B") << "after the untitled document";
}

TEST_F(SaveAllTest, FindsTheDocumentsAgainWhenTabsChangeWhileItAsks) {
    create_window();
    const auto a = write("a.txt", "A");
    const auto b = write("b.txt", "B");
    type("U");
    ASSERT_NO_FATAL_FAILURE(edit(a, "1"));
    ASSERT_NO_FATAL_FAILURE(edit(b, "2"));
    const auto named = scratch_ / "named.txt";
    // An extension closes a document with unsaved changes while the question is open.
    answer_next_save_dialog(named, [&] { window_->close_document(1); });
    EXPECT_TRUE(window_->save_all());
    EXPECT_EQ(on_disk(named), "U");
    EXPECT_EQ(on_disk(a), "A") << "closed before its turn";
    EXPECT_EQ(on_disk(b), "2B");
}

TEST_F(SaveAllTest, ABlockedWriteDoesNotStopTheOthersAndIsReported) {
    if (::geteuid() == 0) {
        GTEST_SKIP() << "root can write to a read-only file";
    }
    create_window();
    const auto a = write("a.txt", "A");
    const auto b = write("b.txt", "B");
    ASSERT_NO_FATAL_FAILURE(edit(a, "1"));
    ASSERT_NO_FATAL_FAILURE(edit(b, "2"));
    std::filesystem::permissions(scratch_, std::filesystem::perms::owner_read |
                                               std::filesystem::perms::owner_exec);
    int prompts = 0;
    const std::function<void()> answer_again = [&] {
        ++prompts;
        answer_next_prompt(QMessageBox::Ok, answer_again);
    };
    answer_next_prompt(QMessageBox::Ok, answer_again);
    EXPECT_FALSE(window_->save_all());
    std::filesystem::permissions(scratch_, std::filesystem::perms::owner_all);
    EXPECT_EQ(prompts, 2) << "one for each of the two documents that could not be written";
}

TEST_F(MainWindowTest, RevertReplacesTheTextWithTheFileAndLeavesTheDocumentClean) {
    create_window();
    const auto path = write("a.txt", "one\ntwo\nthree");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("X");
    ASSERT_TRUE(window_->isWindowModified());
    ASSERT_TRUE(platform::write_file(path, "new\ncontent\nhere\nnow").has_value());
    EXPECT_TRUE(window_->revert());
    EXPECT_EQ(current_text(), "new\ncontent\nhere\nnow");
    EXPECT_FALSE(window_->isWindowModified());
    EXPECT_FALSE(window_->current_document()->is_dirty());
}

TEST_F(MainWindowTest, RevertKeepsEachSelectionAtItsLineAndColumnClampedToTheNewText) {
    create_window();
    const auto path = write("a.txt", "one\ntwo\nthree");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    ASSERT_TRUE(window_->current_document()
                    ->set_selections(core::SelectionSet::from({core::Selection{5, 10}}))
                    .has_value());
    ASSERT_TRUE(platform::write_file(path, "abcdef\nxy").has_value());
    EXPECT_TRUE(window_->revert());
    // Line 1, column 1 stays there; line 2, column 2 is past the end of the shorter text.
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{8, 9}));

    ASSERT_TRUE(platform::write_file(path, "ab").has_value());
    EXPECT_TRUE(window_->revert());
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{2, 2}));
}

TEST_F(MainWindowTest, RevertCanBeUndoneAndThenTheDocumentHasUnsavedChanges) {
    create_window();
    const auto path = write("a.txt", "old");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("X");
    ASSERT_TRUE(window_->revert());
    EXPECT_EQ(current_text(), "old");
    window_->view()->undo();
    EXPECT_EQ(current_text(), "Xold");
    EXPECT_TRUE(window_->isWindowModified());
}

TEST_F(MainWindowTest, RevertDoesNothingForAnUntitledDocumentAndSaysWhenTheFileIsGone) {
    create_window();
    type("typed");
    EXPECT_FALSE(window_->revert());
    EXPECT_EQ(current_text(), "typed");
    EXPECT_TRUE(window_->isWindowModified());

    const auto path = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("!");
    std::filesystem::remove(path);
    EXPECT_FALSE(window_->revert());
    EXPECT_EQ(current_text(), "!A");
    EXPECT_TRUE(window_->status_bar().message().startsWith("Revert failed"));
}

TEST_F(MainWindowTest, RevertTellsTheExtensionsAndTheDocumentIsSavedForThem) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto path = write("a.txt", "one");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("X");
    ASSERT_TRUE(platform::write_file(path, "two").has_value());
    EXPECT_TRUE(window_->revert());
    EXPECT_EQ(current_text(), "two");
    EXPECT_FALSE(window_->current_document()->is_dirty());
}

TEST_F(MainWindowTest, UndoBackToTheSavedStateIsClean) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc").string())));
    type("X");
    ASSERT_TRUE(window_->isWindowModified());
    window_->view()->undo();
    EXPECT_FALSE(window_->isWindowModified());
}

TEST_F(MainWindowTest, FilesKeepTheirLineEndingsAndByteOrderMarkWhenSaved) {
    create_window();
    const auto path = write("crlf.txt", "\xEF\xBB\xBF"
                                        "a\r\nb");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    QKeyEvent end(QEvent::KeyPress, Qt::Key_End, Qt::ControlModifier);
    QApplication::sendEvent(window_->view(), &end);
    QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
    QApplication::sendEvent(window_->view(), &enter);
    type("c");
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(*platform::read_file(path), "\xEF\xBB\xBF"
                                          "a\r\nb\r\nc");
}

TEST_F(MainWindowTest, SaveAsGivesAnUntitledDocumentAFile) {
    create_window();
    type("hello");
    const auto path = scratch_ / "new.txt";
    ASSERT_TRUE(window_->save_as(QString::fromStdString(path.string())));
    EXPECT_EQ(window_->current_uri().file_path(), path);
    EXPECT_EQ(*platform::read_file(path), "hello");
    EXPECT_TRUE(window_->windowTitle().contains("new.txt"));
    EXPECT_FALSE(window_->isWindowModified());
}

TEST_F(MainWindowTest, OpeningAnOpenFileShowsTheExistingDocument) {
    create_window();
    const auto a = write("a.txt", "A");
    const auto b = write("b.txt", "B");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    type("!");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(b.string())));
    EXPECT_EQ(window_->open_document_count(), 3u); // untitled, a, b
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    EXPECT_EQ(window_->open_document_count(), 3u);
    EXPECT_EQ(current_text(), "!A"); // the unsaved edit is still there
}

TEST_F(MainWindowTest, TheStatusBarShowsThePositionThenTheLanguageThenTheExtensionHostState) {
    create_window();
    StatusBar& bar = window_->status_bar();
    const auto ids = bar.item_ids(StatusBarSide::right);
    ASSERT_EQ(ids.size(), 3U);
    EXPECT_EQ(bar.item(ids[0])->text, "Ln 1, Col 1");
    EXPECT_EQ(bar.item(ids[1])->text, "Plain Text");
    EXPECT_TRUE(bar.item(ids[2])->text.startsWith("Extension host"));
    EXPECT_EQ(bar.item_ids(StatusBarSide::left), (std::vector<std::string>{"status.problems"}));
}

TEST_F(MainWindowTest, TheStatusBarSitsAtTheBottomEdgeOfTheWindow) {
    create_window();
    window_->show();
    QApplication::processEvents();
    const StatusBar& bar = window_->status_bar();
    EXPECT_TRUE(bar.isVisible());
    EXPECT_EQ(bar.height(), 22);
    EXPECT_EQ(bar.width(), window_->width());
    EXPECT_EQ(bar.mapTo(window_.get(), QPoint(0, 0)).y() + bar.height(), window_->height());
    EXPECT_GT(window_->view()->mapTo(window_.get(), QPoint(0, 0)).y(), 0);
    EXPECT_LE(window_->view()->mapTo(window_.get(), QPoint(0, window_->view()->height())).y(),
              bar.mapTo(window_.get(), QPoint(0, 0)).y());
}

TEST_F(MainWindowTest, ClickingAStatusBarItemRunsItsCommand) {
    create_window();
    window_->show();
    QApplication::processEvents();
    window_->status_bar().set_item("test.item", StatusBarSide::left,
                                   {.text = "toggle", .command = "workbench.action.togglePanel"});
    ASSERT_FALSE(window_->workbench()->is_visible(Part::panel));

    QTest::mouseClick(&window_->status_bar(), Qt::LeftButton, {},
                      window_->status_bar().item_rect("test.item").center());
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));
}

TEST_F(MainWindowTest, ClickingAStatusBarItemWithAnUnknownCommandSaysSo) {
    create_window();
    window_->show();
    QApplication::processEvents();
    window_->status_bar().set_item("test.item", StatusBarSide::left,
                                   {.text = "broken", .command = "no.such.command"});
    QTest::mouseClick(&window_->status_bar(), Qt::LeftButton, {},
                      window_->status_bar().item_rect("test.item").center());
    EXPECT_TRUE(window_->status_bar().message().contains("no.such.command"));
}

TEST_F(MainWindowTest, ClickingAStatusBarItemDoesNotChangeTheCommandPaletteRecents) {
    create_window();
    window_->show();
    QApplication::processEvents();
    window_->status_bar().set_item("test.item", StatusBarSide::left,
                                   {.text = "toggle", .command = "workbench.action.togglePanel"});
    QTest::mouseClick(&window_->status_bar(), Qt::LeftButton, {},
                      window_->status_bar().item_rect("test.item").center());
    window_->commands().execute("workbench.action.showCommands");
    EXPECT_EQ(window_->command_palette()->list()->model()->index(0, 0).data().toString(),
              first_command_title());
}

TEST_F(MainWindowTest, ShowsTheCursorCountForMultipleCursors) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc abc").string())));
    window_->view()->show();
    const QPoint point = window_->view()->cursor_rect(5).center();
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(point),
                      window_->view()->viewport()->mapToGlobal(QPointF(point)), Qt::LeftButton,
                      Qt::LeftButton, Qt::AltModifier);
    QApplication::sendEvent(window_->view()->viewport(), &press);
    EXPECT_TRUE(label_text("cursors").contains("2 cursors"));
}

TEST_F(MainWindowTest, RendersTheWindow) {
    create_window();
    ASSERT_TRUE(window_->open_file(
        QString::fromStdString(write("sample.txt", "hello, world\nsecond line\n").string())));
    type("A");
    QApplication::processEvents();
    const QImage image = window_->grab().toImage();
    EXPECT_GT(image.width(), 100);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/main_window.png");
    }
}

// --- tabs ---

TEST_F(MainWindowTest, ShowsATabPerOpenDocument) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1", "a.txt", "b.txt"}));
    EXPECT_EQ(window_->tab_strip()->current_index(), 2);
}

TEST_F(MainWindowTest, SelectingATabShowsItsDocument) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    click_tab(1);
    EXPECT_EQ(current_text(), "A");
    EXPECT_EQ(window_->view()->document(), window_->current_document());
    EXPECT_TRUE(window_->windowTitle().contains("a.txt"));
}

TEST_F(MainWindowTest, TheTabOfAnEditedDocumentIsMarkedModified) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    EXPECT_EQ(window_->tab_strip()->tab(1).title, "a.txt");
    EXPECT_FALSE(window_->tab_strip()->tab(1).dirty);
    type("x");
    EXPECT_TRUE(window_->tab_strip()->tab(1).dirty);
    window_->view()->undo();
    EXPECT_EQ(window_->tab_strip()->tab(1).title, "a.txt");
    EXPECT_FALSE(window_->tab_strip()->tab(1).dirty);
    type("x");
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(window_->tab_strip()->tab(1).title, "a.txt");
    EXPECT_FALSE(window_->tab_strip()->tab(1).dirty);
}

TEST_F(MainWindowTest, SaveAsRenamesTheTab) {
    create_window();
    type("hello");
    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "new.txt").string())));
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"new.txt"}));
}

TEST_F(MainWindowTest, AmpersandsInFileNamesAreShownLiterally) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a&b.txt", "").string())));
    EXPECT_EQ(window_->tab_strip()->tab(1).title, "a&b.txt");
}

TEST_F(MainWindowTest, ReorderingTabsKeepsTheShownDocument) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    drag_tab(2, 0); // b.txt moves to the front
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"b.txt", "Untitled-1", "a.txt"}));
    EXPECT_EQ(current_text(), "B");
    click_tab(2);
    EXPECT_EQ(current_text(), "A");
    click_tab(1);
    EXPECT_EQ(window_->current_document()->text().to_string(), "");
    EXPECT_EQ(window_->current_uri().scheme, "untitled");

    drag_tab(0, 2); // and back again, the other direction
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1", "a.txt", "b.txt"}));
    click_tab(2);
    EXPECT_EQ(current_text(), "B");
    click_tab(1);
    EXPECT_EQ(current_text(), "A");
}

TEST_F(MainWindowTest, ClosingTheShownTabShowsTheTabThatWasShownBeforeIt) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    click_tab(1);
    click_tab(3);
    ASSERT_TRUE(window_->close_document(3));
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1", "a.txt", "b.txt"}));
    EXPECT_EQ(current_text(), "A");
    EXPECT_EQ(window_->tab_strip()->current_index(), 1);
}

TEST_F(MainWindowTest, TheSettingDecidesWhetherClosingShowsTheRecentTabOrTheNeighbor) {
    settings_file_ =
        write("settings.json", R"j({"workbench.editor.focusRecentEditorAfterClose": false})j");
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    click_tab(1);
    click_tab(3);
    ASSERT_TRUE(window_->close_document(3));
    EXPECT_EQ(current_text(), "B");

    write("settings.json", R"j({"workbench.editor.focusRecentEditorAfterClose": true})j");
    ASSERT_TRUE(
        wait_until([&] { return window_->settings().editor().focus_recent_editor_after_close; }));
    click_tab(0);
    click_tab(2);
    ASSERT_TRUE(window_->close_document(2));
    EXPECT_EQ(window_->current_uri().scheme, "untitled");
}

TEST_F(MainWindowTest, ClosingTheShownTabShowsItsNeighbour) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    click_tab(1);
    ASSERT_TRUE(window_->close_document(1));
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1", "b.txt"}));
    EXPECT_EQ(current_text(), "B");
    ASSERT_TRUE(window_->close_document(1));
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1"}));
    EXPECT_EQ(window_->current_uri().scheme, "untitled");
}

TEST_F(MainWindowTest, ClosingAnotherTabKeepsTheShownDocument) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->close_document(0));
    EXPECT_EQ(current_text(), "B");
    EXPECT_EQ(window_->tab_strip()->current_index(), 1);
    ASSERT_TRUE(window_->close_document(0));
    EXPECT_EQ(current_text(), "B");
    EXPECT_EQ(window_->tab_strip()->current_index(), 0);
    EXPECT_EQ(window_->open_document_count(), 1u);
}

TEST_F(MainWindowTest, TheCloseButtonClosesTheTab) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    click_close_button(1);
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1"}));
}

TEST_F(MainWindowTest, AMiddleClickOnATabClosesIt) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    const QPoint at = window_->tab_strip()->tab_rect(1).center();
    send_mouse(QEvent::MouseButtonPress, at, Qt::MiddleButton, Qt::MiddleButton);
    send_mouse(QEvent::MouseButtonRelease, at, Qt::MiddleButton, Qt::NoButton);
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1", "b.txt"}));
}

TEST_F(MainWindowTest, CloseOthersKeepsOnlyTheTabTheMenuIsFor) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    choose_from_tab_menu(2, "Close Others");
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"b.txt"}));
    EXPECT_EQ(current_text(), "B");
}

TEST_F(MainWindowTest, CloseToTheRightClosesTheTabsAfterTheOneTheMenuIsFor) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    choose_from_tab_menu(1, "Close to the Right");
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1", "a.txt"}));
    EXPECT_EQ(current_text(), "A");
}

TEST_F(MainWindowTest, CloseSavedClosesTheTabsWithoutUnsavedChanges) {
    create_window(false, true);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    type("!");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    answer_next_prompt(QMessageBox::Cancel);
    choose_from_tab_menu(0, "Close Saved");
    EXPECT_FALSE(prompt_shown_);
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"a.txt"}));
    EXPECT_EQ(current_text(), "!A");
}

TEST_F(MainWindowTest, CloseSavedWithEverythingSavedLeavesTheEditorAreaEmpty) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    choose_from_tab_menu(0, "Close Saved");
    expect_no_editor();
}

TEST_F(MainWindowTest, CancellingTheQuestionOfCloseOthersStopsClosing) {
    create_window(false, true);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    type("!");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    answer_next_prompt(QMessageBox::Cancel);
    choose_from_tab_menu(3, "Close Others");
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"a.txt", "b.txt", "c.txt"}));
}

TEST_F(MainWindowTest, DiscardingInTheQuestionOfCloseOthersClosesTheTab) {
    create_window(false, true);
    const auto path = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("!");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    answer_next_prompt(QMessageBox::Discard);
    choose_from_tab_menu(2, "Close Others");
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"b.txt"}));
    EXPECT_EQ(*platform::read_file(path), "A");
}

TEST_F(MainWindowTest, CopyPathPutsTheFilesPathOnTheClipboard) {
    create_window();
    const auto path = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    QApplication::clipboard()->setText("something else");
    choose_from_tab_menu(1, "Copy Path");
    EXPECT_EQ(QApplication::clipboard()->text(), QString::fromStdString(path.string()));
}

TEST_F(MainWindowTest, AnUntitledTabHasNoPathToCopy) {
    create_window();
    EXPECT_FALSE(window_->tab_strip()->tab(0).has_path);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    EXPECT_TRUE(window_->tab_strip()->tab(1).has_path);
}

TEST_F(MainWindowTest, ATabShowsThePathOfItsFileAsItsToolTip) {
    create_window();
    const auto path = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    EXPECT_EQ(window_->tab_strip()->tab(1).tooltip, QString::fromStdString(path.string()));
}

TEST_F(MainWindowTest, ClosingTheLastDocumentLeavesTheEditorAreaEmpty) {
    create_window();
    type("scratch");
    window_->commands().execute("actions.find");
    ASSERT_TRUE(window_->find_bar()->isVisible());
    window_->view()->setFocus();
    ASSERT_TRUE(window_->close_document(0));
    expect_no_editor();
    EXPECT_EQ(window_->windowTitle(), "Anvil");
    EXPECT_FALSE(window_->isWindowModified());
    EXPECT_FALSE(window_->find_bar()->isVisible());
    EXPECT_EQ(QApplication::focusWidget(), window_->editor_area()->focused_group());

    new_untitled();
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1"}));
    EXPECT_EQ(current_text(), "");
}

TEST_F(MainWindowTest, TheCloseEditorCommandAndReopeningWorkAroundAnEmptyEditorArea) {
    create_window();
    const auto path = write("a.txt", "A");
    ASSERT_TRUE(window_->close_document(0));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    window_->commands().execute("workbench.action.closeActiveEditor");
    expect_no_editor();
    window_->commands().execute("workbench.action.reopenClosedEditor");
    ASSERT_EQ(window_->open_document_count(), 1u);
    EXPECT_EQ(window_->current_uri().file_path(), path);
}

TEST_F(MainWindowTest, ClosedFilesReopenFromDisk) {
    create_window();
    const auto path = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("!"); // discarded: confirmation is off
    ASSERT_TRUE(window_->close_document(1));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    EXPECT_EQ(current_text(), "A");
    EXPECT_FALSE(window_->isWindowModified());
    EXPECT_EQ(window_->open_document_count(), 2u);
}

TEST_F(MainWindowTest, ClosingAModifiedTabAsksAndDiscardClosesIt) {
    create_window(false, true);
    const auto path = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("!");
    answer_next_prompt(QMessageBox::Discard);
    EXPECT_TRUE(window_->close_document(1));
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(window_->open_document_count(), 1u);
    EXPECT_EQ(*platform::read_file(path), "A");
}

TEST_F(MainWindowTest, ClosingAModifiedTabAsksAndSaveWritesTheFile) {
    create_window(false, true);
    const auto path = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("!");
    answer_next_prompt(QMessageBox::Save);
    EXPECT_TRUE(window_->close_document(1));
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(window_->open_document_count(), 1u);
    EXPECT_EQ(*platform::read_file(path), "!A");
}

TEST_F(MainWindowTest, SavingFromTheClosePromptWritesTheDocumentBeingClosed) {
    create_window(false, true);
    const auto a = write("a.txt", "A");
    const auto b = write("b.txt", "B");
    const auto c = write("c.txt", "C");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    type("!");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(b.string())));

    // An extension can show another document while the question is open.
    answer_next_prompt(QMessageBox::Save,
                       [&] { window_->open_file(QString::fromStdString(c.string())); });
    EXPECT_TRUE(window_->close_document(1));
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(*platform::read_file(a), "!A");
    EXPECT_EQ(*platform::read_file(c), "C");
    // A new tab opens to the right of the active one, which was a.txt when c.txt opened.
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1", "c.txt", "b.txt"}));
}

TEST_F(MainWindowTest, SavingFromTheQuitPromptWritesTheDocumentBeingAskedAbout) {
    create_window(false, true);
    const auto a = write("a.txt", "A");
    const auto c = write("c.txt", "C");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    type("!");

    answer_next_prompt(QMessageBox::Save,
                       [&] { window_->open_file(QString::fromStdString(c.string())); });
    EXPECT_TRUE(window_->close());
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(*platform::read_file(a), "!A");
}

TEST_F(MainWindowTest, CancellingTheCloseKeepsTheTab) {
    create_window(false, true);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    type("!");
    click_tab(0);
    answer_next_prompt(QMessageBox::Cancel);
    EXPECT_FALSE(window_->close_document(1));
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(window_->open_document_count(), 2u);
    EXPECT_EQ(current_text(), "!A"); // the tab being closed is shown while the question is asked
}

TEST_F(MainWindowTest, ClosingACleanTabDoesNotAsk) {
    create_window(false, true);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    answer_next_prompt(QMessageBox::Cancel);
    EXPECT_TRUE(window_->close_document(1));
    EXPECT_FALSE(prompt_shown_);
}

TEST_F(MainWindowTest, ExtensionsSeeDocumentsClose) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto a = write("a.txt", "A");
    const auto b = write("b.txt", "B");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(b.string())));
    ASSERT_EQ(run("anvil.docs.openDocuments").size(), 3u);

    ASSERT_TRUE(window_->close_document(1));
    EXPECT_EQ(run("anvil.docs.closes"),
              json::parse("[\"" + core::Uri::file(a).to_string() + "\"]"));
    const json open = run("anvil.docs.openDocuments");
    EXPECT_EQ(open.size(), 2u);
    EXPECT_TRUE(std::find(open.begin(), open.end(), core::Uri::file(a).to_string()) == open.end());
}

TEST_F(MainWindowTest, TheWindowTitleNamesTheWorkspaceFolder) {
    std::filesystem::create_directories(scratch_ / "project");
    workspace_ = *core::Workspace::open(scratch_ / "project");
    custom_title_bar_ = true;
    create_window();
    EXPECT_EQ(window_->windowTitle(), "Untitled-1 — project — Anvil[*]");

    const auto file = write("notes.txt", "x");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(file.string())));
    EXPECT_EQ(window_->windowTitle(), "notes.txt — project — Anvil[*]");

    window_->commands().execute("workbench.action.splitEditor");
    EXPECT_EQ(window_->windowTitle(), "project — Anvil");
    EXPECT_EQ(window_->title_bar()->command_center()->text(), "project");
}

TEST_F(MainWindowTest, ExtensionsSeeTheWorkspaceFolder) {
    std::filesystem::create_directories(scratch_ / "project");
    workspace_ = *core::Workspace::open(scratch_ / "project");
    extension_dirs_ = {ANVIL_WORKSPACE_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    const json seen = run("anvil.workspace.report", json::array({"/elsewhere"}));
    EXPECT_EQ(seen["name"], "project");
    ASSERT_EQ(seen["folders"].size(), 1u);
    EXPECT_EQ(seen["folders"][0]["path"], workspace_->folder.generic_string());
}

TEST_F(MainWindowTest, ExtensionsReadTheSettingsAndHearOfTheirChanges) {
    settings_file_ = write("settings.json", R"j({
        "editor.tabSize": 2,
        "[python]": {"editor.tabSize": 8}
    })j");
    extension_dirs_ = {ANVIL_CONFIGURATION_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    const json started = run("anvil.configuration.report");
    EXPECT_EQ(started, json::parse(R"j({
        "greeting": "hello", "userGreeting": null, "limits": {"depth": 3}, "enabled": false,
        "tabSize": 2, "insertSpaces": true, "pythonTabSize": 8
    })j"));
    EXPECT_EQ(run("anvil.configuration.changes"), json::array());

    write("settings.json", R"j({
        "editor": {"tabSize": 2},
        "anvilFixture.greeting": "hi",
        "[python]": {"editor.tabSize": 3}
    })j");
    json changes;
    ASSERT_TRUE(wait_until([&] {
        changes = run("anvil.configuration.changes");
        return !changes.empty();
    }));

    ASSERT_EQ(changes.size(), 1u);
    EXPECT_EQ(changes[0], json::parse(R"j({
        "section": true, "greeting": true, "tabSize": true, "pythonTabSize": true,
        "insertSpaces": false,
        "read": {
            "greeting": "hi", "userGreeting": "hi", "limits": {"depth": 3}, "enabled": false,
            "tabSize": 2, "insertSpaces": true, "pythonTabSize": 3
        }
    })j"));

    std::filesystem::create_directories(scratch_ / "project");
    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    ASSERT_TRUE(wait_host_ready());
    EXPECT_EQ(run("anvil.configuration.report"), changes[0]["read"]);
}

TEST_F(MainWindowTest, TheDiagnosticsOfExtensionsStayUntilTheyAreClearedOrTheirHostIsGone) {
    extension_dirs_ = {ANVIL_DIAGNOSTICS_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    const auto first = scratch_ / "first.txt";
    const json paths = json::array({first.string(), (scratch_ / "second.txt").string()});
    const auto reported = [&] { return window_->diagnostics().of(core::Uri::file(first)).size(); };
    const auto set = [&] {
        run("anvil.diagnostics.set", paths);
        return wait_until([&] { return reported() == 2; });
    };

    ASSERT_TRUE(set());
    EXPECT_EQ(window_->diagnostics().counts(),
              (core::DiagnosticStore::Counts{.errors = 1, .warnings = 1}));
    run("anvil.diagnostics.clear");
    EXPECT_TRUE(wait_until([&] { return reported() == 0; }));

    ASSERT_TRUE(set());
    std::filesystem::create_directories(scratch_ / "project");
    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    EXPECT_EQ(reported(), 0u) << "after a restart";
    ASSERT_TRUE(wait_host_ready());

    ASSERT_TRUE(set());
    window_->bridge().host()->commands().execute("anvil.diagnostics.die", "[]",
                                                 [](const exthost::CallResult&) {});
    EXPECT_TRUE(wait_until([&] { return !window_->bridge().running(); }));
    EXPECT_EQ(reported(), 0u) << "after the host stopped";
}

TEST_F(MainWindowTest, TheEditorsOfADocumentMarkWhatExtensionsReportOfIt) {
    extension_dirs_ = {ANVIL_DIAGNOSTICS_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    const auto first = write("first.txt", "aaaa\nbbbb\ncccc\n");
    const auto second = write("second.txt", "dddd\n");
    const json paths = json::array({first.string(), second.string()});
    using Spans = std::vector<std::pair<std::size_t, std::size_t>>;
    const auto spans = [](const ui::EditorView* view) {
        Spans result;
        if (view->diagnostic_marks()) {
            for (const core::DiagnosticMark& mark : view->diagnostic_marks()->in(0, 1000)) {
                result.emplace_back(mark.begin, mark.end);
            }
        }
        std::ranges::sort(result);
        return result;
    };

    // Reported before the document is opened.
    run("anvil.diagnostics.set", paths);
    ASSERT_TRUE(wait_until([&] { return window_->diagnostics().counts().errors == 1; }));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(first.string())));
    ui::EditorView* left = window_->view();
    EXPECT_EQ(spans(left), (Spans{{1, 4}, {11, 14}}));
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        QApplication::processEvents();
        window_->grab().save(QString::fromUtf8(directory) + "/window_diagnostics.png");
    }

    window_->commands().execute("workbench.action.splitEditor");
    window_->editor_layout().open(window_->editor_layout().focused(), core::Uri::file(first));
    QApplication::processEvents();
    ui::EditorView* right = window_->view();
    ASSERT_NE(left, right);
    EXPECT_EQ(spans(right), spans(left));

    // Typing moves them, in every editor of the document.
    right->select_range({0, 0});
    type(">>");
    EXPECT_EQ(spans(right), (Spans{{3, 6}, {13, 16}}));
    EXPECT_EQ(spans(left), spans(right));

    run("anvil.diagnostics.change", paths);
    EXPECT_TRUE(wait_until([&] { return spans(left).size() == 1; }));
    EXPECT_EQ(spans(left), (Spans{{1, 4}})) << "a new report is placed where it says";
    EXPECT_EQ(spans(right), spans(left));

    // The editor without the focus, whose caret does not blink, is painted again.
    PaintCounter painted;
    left->viewport()->installEventFilter(&painted);
    QApplication::processEvents();
    painted.paints = 0;
    run("anvil.diagnostics.clear");
    EXPECT_TRUE(wait_until([&] { return spans(left).empty(); }));
    EXPECT_TRUE(wait_until([&] { return painted.paints > 0; }));
    left->viewport()->removeEventFilter(&painted);

    // Another document has its own, also after the first was shown.
    run("anvil.diagnostics.set", paths);
    ASSERT_TRUE(wait_until([&] { return !spans(left).empty(); }));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(second.string())));
    EXPECT_EQ(spans(window_->view()), (Spans{{1, 3}}));

    // A closed document is marked from what was reported when it is opened again, and not from
    // where its marks had moved.
    ASSERT_TRUE(window_->open_file(QString::fromStdString(first.string())));
    window_->view()->select_range({0, 0});
    type("++");
    const core::Uri closed = core::Uri::file(first);
    while (!window_->editor_layout().locations(closed).empty()) {
        const auto location = window_->editor_layout().locations(closed).front();
        window_->editor_layout().focus(location.group);
        ASSERT_TRUE(window_->close_document(location.index));
    }
    window_->commands().execute("workbench.action.files.newUntitledFile");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(first.string())));
    QApplication::processEvents();
    ASSERT_FALSE(spans(window_->view()).empty());
    EXPECT_EQ(spans(window_->view()).front(), (std::pair<std::size_t, std::size_t>{1, 4}));

    // Under another name it has the diagnostics of that name, which are none.
    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "third.txt").string())));
    EXPECT_TRUE(spans(window_->view()).empty());
}

TEST_F(MainWindowTest, TheProblemsCommandKeyAndStatusItemShowAndHideTheView) {
    create_window();
    const auto shown = [&] {
        return window_->workbench()->is_visible(Part::panel) &&
               window_->findChild<ui::ProblemsView*>() != nullptr;
    };
    const ui::StatusBarItem* item = window_->status_bar().item("status.problems");
    ASSERT_NE(item, nullptr);
    EXPECT_EQ(item->text, "$(error) 0 $(warning) 0");
    EXPECT_EQ(item->tooltip, "No Problems");
    EXPECT_EQ(item->accessible_name, "No Problems");
    EXPECT_EQ(item->command, "workbench.actions.view.toggleProblems");
    ASSERT_FALSE(shown());

    QTest::keyClick(window_->view(), Qt::Key_M, Qt::ControlModifier | Qt::ShiftModifier);
    ASSERT_TRUE(wait_until(shown));
    auto* view = window_->findChild<ui::ProblemsView*>();
    EXPECT_EQ(view->message(), "No problems have been detected in the workspace.");
    EXPECT_TRUE(view->hasFocus());

    // With the focus in the view, the command closes it.
    window_->commands().execute("workbench.actions.view.problems");
    EXPECT_FALSE(window_->workbench()->is_visible(Part::panel));
    EXPECT_TRUE(window_->view()->hasFocus());

    // Without the focus, it takes the focus and leaves the view open, and the toggle of the
    // status item closes it.
    window_->commands().execute("workbench.actions.view.toggleProblems");
    ASSERT_TRUE(window_->workbench()->is_visible(Part::panel));
    window_->view()->setFocus();
    window_->commands().execute("workbench.actions.view.problems");
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));
    EXPECT_TRUE(view->hasFocus());
    window_->view()->setFocus();
    window_->commands().execute("workbench.actions.view.toggleProblems");
    EXPECT_FALSE(window_->workbench()->is_visible(Part::panel));

    const QRect area = window_->status_bar().item_rect("status.problems");
    QTest::mouseClick(&window_->status_bar(), Qt::LeftButton, {}, area.center());
    EXPECT_TRUE(wait_until([&] { return window_->workbench()->is_visible(Part::panel); }));
}

TEST_F(MainWindowTest, TheProblemsOfExtensionsAreCountedListedAndOpened) {
    extension_dirs_ = {ANVIL_DIAGNOSTICS_EXTENSION};
    std::filesystem::create_directories(scratch_ / "project" / "src");
    workspace_ = *core::Workspace::open(scratch_ / "project");
    create_window(true);
    if (!window_) {
        return;
    }
    const auto first = write("project/src/first.txt", "aaaa\nbbbb\ncccc\n");
    const auto second = write("project/second.txt", "dddd\n");
    window_->commands().execute("workbench.actions.view.problems");
    auto* view = window_->findChild<ui::ProblemsView*>();
    ASSERT_NE(view, nullptr);
    const auto text = [&] {
        return window_->status_bar().item("status.problems")->text.toStdString();
    };

    run("anvil.diagnostics.set", json::array({first.string(), second.string()}));
    ASSERT_TRUE(wait_until([&] { return view->message().isEmpty(); }));
    EXPECT_EQ(text(), "$(error) 1 $(warning) 1");
    EXPECT_EQ(window_->status_bar().item("status.problems")->tooltip, "Errors: 1, Warnings: 1");
    const QAbstractItemModel* model = view->tree()->model();
    ASSERT_EQ(model->rowCount(), 1) << "the second file has only a hint";
    const QModelIndex file = model->index(0, 0);
    EXPECT_EQ(file.data().toString(), "first.txt src, 2 problem(s)");
    ASSERT_EQ(model->rowCount(file), 2);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        QApplication::processEvents();
        window_->grab().save(QString::fromUtf8(directory) + "/window_problems.png");
    }

    // The error is first; Enter opens its file and selects it.
    view->tree()->setCurrentIndex(model->index(0, 0, file));
    QTest::keyClick(view->tree(), Qt::Key_Return);
    ASSERT_NE(window_->view()->document(), nullptr);
    EXPECT_TRUE(window_->view()->hasFocus());
    const core::Selection selected = window_->view()->document()->selections().primary();
    EXPECT_EQ((std::pair(selected.anchor, selected.active)),
              (std::pair<std::size_t, std::size_t>{1, 4}));

    // A click shows the warning and leaves the focus in the view.
    view->tree()->setFocus();
    const QRect row = view->tree()->visualRect(model->index(1, 0, file));
    QTest::mouseClick(view->tree()->viewport(), Qt::LeftButton, {}, row.center());
    EXPECT_EQ(window_->view()->document()->selections().primary().anchor, 11u);
    EXPECT_TRUE(view->tree()->hasFocus());

    run("anvil.diagnostics.change", json::array({first.string()}));
    ASSERT_TRUE(wait_until([&] { return model->rowCount(model->index(0, 0)) == 1; }));
    EXPECT_EQ(text(), "$(error) 0 $(warning) 0 $(info) 1");
    EXPECT_EQ(window_->status_bar().item("status.problems")->tooltip, "Infos: 1");

    // A restart takes the problems away, and the labels follow the folder of the window.
    window_->close_folder();
    EXPECT_TRUE(wait_until([&] { return !view->message().isEmpty(); }));
    EXPECT_EQ(text(), "$(error) 0 $(warning) 0");
    ASSERT_TRUE(wait_host_ready());
    run("anvil.diagnostics.set", json::array({first.string(), second.string()}));
    ASSERT_TRUE(wait_until([&] { return model->rowCount() == 1; }));
    EXPECT_EQ(model->index(0, 0).data().toString().toStdString(),
              "first.txt " + first.parent_path().string() + ", 2 problem(s)");
}

TEST_F(MainWindowTest, OpeningAFolderRestartsTheExtensionHostWithIt) {
    std::filesystem::create_directories(scratch_ / "project");
    extension_dirs_ = {ANVIL_WORKSPACE_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    const json before = run("anvil.workspace.report", json::array({"/x"}));
    EXPECT_TRUE(before["folders"].empty());
    const long old_pid = before["pid"].get<long>();

    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    ASSERT_TRUE(wait_host_ready());

    ASSERT_TRUE(window_->workspace().has_value());
    EXPECT_EQ(window_->workspace()->name, "project");
    const json after = run("anvil.workspace.report", json::array({"/x"}));
    ASSERT_EQ(after["folders"].size(), 1u);
    EXPECT_EQ(after["folders"][0]["path"], window_->workspace()->folder.generic_string());
    EXPECT_EQ(after["name"], "project");
    EXPECT_NE(after["pid"].get<long>(), old_pid);
    EXPECT_NE(::kill(static_cast<pid_t>(old_pid), 0), 0) << "the old extension host still runs";
    EXPECT_TRUE(window_->bridge().host()->commands().extension_commands().contains(
        "anvil.workspace.report"));

    EXPECT_TRUE(window_->open_folder(scratch_ / "project"));
    EXPECT_EQ(run("anvil.workspace.report", json::array({"/x"}))["pid"].get<long>(),
              after["pid"].get<long>())
        << "opening the folder that is open restarted the host";
}

TEST_F(MainWindowTest, ClosingTheFolderRestartsTheExtensionHostWithoutOne) {
    std::filesystem::create_directories(scratch_ / "project");
    workspace_ = *core::Workspace::open(scratch_ / "project");
    extension_dirs_ = {ANVIL_WORKSPACE_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    const long old_pid = run("anvil.workspace.report", json::array({"/x"}))["pid"].get<long>();

    window_->close_folder();
    ASSERT_TRUE(wait_host_ready());

    EXPECT_FALSE(window_->workspace().has_value());
    const json after = run("anvil.workspace.report", json::array({"/x"}));
    EXPECT_TRUE(after["folders"].empty());
    EXPECT_EQ(after["name"], nullptr);
    EXPECT_NE(after["pid"].get<long>(), old_pid);
    EXPECT_NE(::kill(static_cast<pid_t>(old_pid), 0), 0) << "the old extension host still runs";
}

TEST_F(MainWindowTest, ChangingTheFolderClosesTheEditorsAndTheNewHostHasThoseOfTheNewOne) {
    std::filesystem::create_directories(scratch_ / "project");
    extension_dirs_ = {ANVIL_WORKSPACE_EXTENSION};
    create_window(true, true);
    if (!window_) {
        return;
    }
    const auto saved = write("saved.txt", "on disk");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(saved.string())));
    type("unsaved edit");
    const auto titles = tab_titles();

    answer_next_prompt(QMessageBox::Cancel);
    EXPECT_FALSE(window_->open_folder(scratch_ / "project"));
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(tab_titles(), titles);
    EXPECT_FALSE(window_->workspace().has_value());
    EXPECT_TRUE(window_->current_document()->is_dirty());

    answer_next_prompt(QMessageBox::Discard);
    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    ASSERT_TRUE(wait_host_ready());
    expect_no_editor();
    const json seen = run("anvil.workspace.report", json::array({"/x"}));
    EXPECT_TRUE(seen["documents"].empty()) << seen["documents"].dump();
    EXPECT_TRUE(seen["activeEditor"].is_null()) << seen.dump();
}

TEST_F(MainWindowTest, ARequestInFlightWhenTheHostRestartsFailsWithAnErrorThatSaysSo) {
    std::filesystem::create_directories(scratch_ / "project");
    extension_dirs_ = {ANVIL_WORKSPACE_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    std::optional<exthost::CallResult> result;
    window_->bridge().host()->commands().execute(
        "anvil.workspace.hang", "[]", [&](exthost::CallResult r) { result = std::move(r); });
    ASSERT_TRUE(
        wait_until([&] { return window_->bridge().host()->state() == exthost::HostState::ready; }));
    QTest::qWait(300);
    ASSERT_FALSE(result.has_value());

    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));

    ASSERT_TRUE(result.has_value());
    ASSERT_FALSE(result->has_value());
    EXPECT_NE(result->error().find("restarted"), std::string::npos) << result->error();
}

TEST_F(MainWindowTest, OpenFolderAsksForAFolderAndCancellingChangesNothing) {
    std::filesystem::create_directories(scratch_ / "project");
    extension_dirs_ = {ANVIL_WORKSPACE_EXTENSION};
    int asked = 0;
    std::optional<std::filesystem::path> answer;
    choose_folder_ = [&] {
        ++asked;
        return answer;
    };
    create_window(true);
    if (!window_) {
        return;
    }
    const long pid = run("anvil.workspace.report", json::array({"/x"}))["pid"].get<long>();

    ASSERT_TRUE(window_->commands().execute("workbench.action.files.openFolder"));
    EXPECT_EQ(asked, 0) << "the command must return before the host it runs in can be replaced";
    ASSERT_TRUE(wait_until([&] { return asked == 1; }));
    QTest::qWait(100);
    EXPECT_FALSE(window_->workspace().has_value());
    EXPECT_EQ(run("anvil.workspace.report", json::array({"/x"}))["pid"].get<long>(), pid);

    answer = scratch_ / "project";
    ASSERT_TRUE(window_->commands().execute("workbench.action.files.openFolder"));
    ASSERT_TRUE(wait_until([&] { return window_->workspace().has_value(); }));
    ASSERT_TRUE(wait_host_ready());
    EXPECT_EQ(run("anvil.workspace.report", json::array({"/x"}))["folders"].size(), 1u);
}

TEST_F(MainWindowTest, OpenFolderAndCloseFolderAreInTheMenuAndFollowTheWorkspace) {
    std::filesystem::create_directories(scratch_ / "project");
    create_window();
    QAction* open = menu_action("workbench.action.files.openFolder");
    ASSERT_NE(open, nullptr);
    EXPECT_TRUE(open->isEnabled());
    EXPECT_EQ(menu_action("workbench.action.closeFolder"), nullptr);

    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    QAction* close = menu_action("workbench.action.closeFolder");
    ASSERT_NE(close, nullptr);
    EXPECT_TRUE(close->isEnabled());
    EXPECT_EQ(window_->windowTitle(), "project — Anvil");

    close->trigger();
    EXPECT_TRUE(window_->workspace().has_value())
        << "the command must return before the host it runs in can be replaced";
    ASSERT_TRUE(wait_until([&] { return !window_->workspace().has_value(); }));
    EXPECT_EQ(window_->windowTitle(), "Anvil");
    expect_no_editor();
    EXPECT_EQ(menu_action("workbench.action.closeFolder"), nullptr);
}

TEST_F(MainWindowTest, OpeningAFileInsteadOfAFolderChangesNothing) {
    create_window();
    const auto file = write("a.txt", "x");
    EXPECT_FALSE(window_->open_folder(file));
    EXPECT_FALSE(window_->open_folder(scratch_ / "missing"));
    EXPECT_FALSE(window_->workspace().has_value());
}

TEST_F(MainWindowTest, AnExtensionHostThatStoppedStartsAgainWhenAFolderIsOpened) {
    std::filesystem::create_directories(scratch_ / "project");
    extension_dirs_ = {ANVIL_WORKSPACE_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    window_->bridge().host()->commands().execute("anvil.workspace.die", "[]",
                                                 [](exthost::CallResult) {});
    ASSERT_TRUE(wait_until([&] { return !window_->bridge().running(); }));

    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    ASSERT_TRUE(window_->bridge().running());
    ASSERT_TRUE(wait_host_ready());
    EXPECT_EQ(run("anvil.workspace.report", json::array({"/x"}))["folders"].size(), 1u);
}

TEST_F(MainWindowTest, OpeningAFolderWithoutAnExtensionHostShowsItsName) {
    std::filesystem::create_directories(scratch_ / "project");
    create_window();
    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    EXPECT_EQ(window_->windowTitle(), "project — Anvil");
    expect_no_editor();
    EXPECT_FALSE(window_->bridge().running());
}

TEST_F(MainWindowTest, ClosingTheShownDocumentMakesTheNeighbourActiveInExtensions) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto a = write("a.txt", "A");
    const auto b = write("b.txt", "B");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(b.string())));
    ASSERT_TRUE(window_->close_document(2));
    EXPECT_EQ(run("anvil.docs.active")["uri"], core::Uri::file(a).to_string());
}

TEST_F(MainWindowTest, AReopenedFileIsAFreshDocumentForExtensions) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto path = write("a.txt", "A");
    const std::string uri = core::Uri::file(path).to_string();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("!");
    ASSERT_TRUE(window_->close_document(1));
    ASSERT_EQ(run("anvil.docs.closes").size(), 1u);

    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    const json active = run("anvil.docs.active");
    EXPECT_EQ(active["uri"], uri);
    EXPECT_EQ(active["text"], "A");
    EXPECT_FALSE(active["isDirty"].get<bool>());
    type("?");
    EXPECT_EQ(run("anvil.docs.active")["text"], "?A");
}

TEST_F(MainWindowTest, ExtensionsEditingAnotherDocumentUpdateItsTab) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto a = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(run("anvil.docs.workspaceEdit", json::array({a.string()})).get<bool>());
    ASSERT_TRUE(wait_until([&] { return window_->tab_strip()->tab(1).dirty; }));
    EXPECT_EQ(window_->tab_strip()->current_index(), 2);
}

TEST_F(MainWindowTest, ARenamedFileKeepsItsTabItsChangesAndItsHistory) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto a = write("a.txt", "A");
    const auto b = scratch_ / "renamed" / "b.txt";
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    type("!");
    ASSERT_TRUE(window_->tab_strip()->tab(1).dirty);

    ASSERT_TRUE(run("anvil.docs.fileEdit", file_edit({step("rename", a, b)})).get<bool>());
    ASSERT_TRUE(wait_until([&] { return window_->tab_strip()->tab(1).title == "b.txt"; }));
    EXPECT_EQ(window_->tab_strip()->count(), 2);
    EXPECT_TRUE(window_->tab_strip()->tab(1).dirty);
    EXPECT_EQ(window_->view()->document()->text().to_string(), "!A");
    EXPECT_FALSE(std::filesystem::exists(a));
    EXPECT_EQ(*platform::read_file(b), "A");

    const json active = run("anvil.docs.active");
    EXPECT_EQ(active["uri"], core::Uri::file(b).to_string());
    EXPECT_EQ(active["text"], "!A");
    EXPECT_TRUE(extension_has_document(core::Uri::file(b)));
    EXPECT_FALSE(extension_has_document(core::Uri::file(a)));

    window_->commands().execute("undo");
    EXPECT_EQ(window_->view()->document()->text().to_string(), "A");
    type("?");
    EXPECT_EQ(run("anvil.docs.active")["text"], "?A");
    window_->commands().execute("workbench.action.files.save");
    EXPECT_EQ(*platform::read_file(b), "?A");
    EXPECT_FALSE(window_->tab_strip()->tab(1).dirty);
}

TEST_F(MainWindowTest, ARenamedDirectoryRenamesTheTabsOfItsFiles) {
    create_window(true);
    if (!window_) {
        return;
    }
    std::filesystem::create_directories(scratch_ / "dir");
    const auto x = write("dir/x.txt", "X");
    const auto y = write("dir/y.txt", "Y");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(x.string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(y.string())));
    ASSERT_TRUE(run("anvil.docs.fileEdit",
                    file_edit({step("rename", scratch_ / "dir", scratch_ / "moved")}))
                    .get<bool>());
    ASSERT_TRUE(wait_until([&] { return window_->tab_strip()->tab(2).tooltip.contains("moved"); }));
    EXPECT_TRUE(window_->tab_strip()->tab(1).tooltip.contains("moved"));
    EXPECT_EQ(window_->tab_strip()->count(), 3);
    EXPECT_EQ(window_->view()->document()->text().to_string(), "Y");
}

TEST_F(MainWindowTest, ADeletedFileClosesItsCleanDocumentInEveryGroup) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto a = write("a.txt", "A");
    const auto b = write("b.txt", "B");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(b.string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    const core::Uri uri = core::Uri::file(a);
    window_->commands().execute("workbench.action.splitEditor");
    window_->editor_layout().open(window_->editor_layout().focused(), uri);
    ASSERT_EQ(window_->editor_layout().locations(uri).size(), 2u);

    ASSERT_TRUE(run("anvil.docs.fileEdit", file_edit({step("delete", a)})).get<bool>());
    ASSERT_TRUE(wait_until([&] { return window_->editor_layout().locations(uri).empty(); }));
    EXPECT_FALSE(std::filesystem::exists(a));
    EXPECT_TRUE(extension_has_document(core::Uri::file(b)));
    EXPECT_FALSE(extension_has_document(uri));
}

TEST_F(MainWindowTest, ExtensionsSeeNoActiveEditorWithoutAnEditorInTheFocusedGroup) {
    std::filesystem::create_directories(scratch_ / "project");
    extension_dirs_ = {ANVIL_WORKSPACE_EXTENSION};
    untitled_if_empty_ = false;
    create_window(true);
    if (!window_) {
        return;
    }
    const auto active = [this] {
        return run("anvil.workspace.report", json::array({"/x"}))["activeEditor"];
    };
    EXPECT_TRUE(active().is_null());

    const auto path = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    const std::string uri = core::Uri::file(path).to_string();
    EXPECT_EQ(active(), uri);

    window_->commands().execute("workbench.action.splitEditor");
    EXPECT_TRUE(active().is_null()) << "the focused group is empty";
    window_->commands().execute("workbench.action.focusPreviousGroup");
    EXPECT_EQ(active(), uri);

    window_->commands().execute("workbench.action.closeGroup");
    EXPECT_TRUE(active().is_null());
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    EXPECT_EQ(active(), uri);
    ASSERT_TRUE(window_->close_document(0));
    EXPECT_TRUE(active().is_null()) << "the last editor is closed";
}

TEST_F(MainWindowTest, DeletingTheOnlyOpenFileLeavesTheEditorAreaEmpty) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto a = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    ASSERT_TRUE(window_->close_document(0));
    ASSERT_EQ(window_->tab_strip()->count(), 1);
    ASSERT_EQ(window_->tab_strip()->tab(0).title, "a.txt");
    ASSERT_TRUE(run("anvil.docs.fileEdit", file_edit({step("delete", a)})).get<bool>());
    ASSERT_TRUE(wait_until([&] { return window_->tab_strip()->count() == 0; }));
    expect_no_editor();
}

TEST_F(MainWindowTest, ADeletedFileKeepsItsDirtyDocumentOpenAndSavingWritesItAgain) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto a = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    type("!");
    ASSERT_TRUE(run("anvil.docs.fileEdit", file_edit({step("delete", a)})).get<bool>());
    EXPECT_FALSE(std::filesystem::exists(a));
    EXPECT_EQ(window_->tab_strip()->count(), 2);
    EXPECT_EQ(window_->tab_strip()->tab(1).title, "a.txt");
    EXPECT_TRUE(window_->tab_strip()->tab(1).dirty);
    EXPECT_EQ(window_->view()->document()->text().to_string(), "!A");
    EXPECT_TRUE(extension_has_document(core::Uri::file(a)));

    window_->commands().execute("workbench.action.files.save");
    EXPECT_EQ(*platform::read_file(a), "!A");
    EXPECT_FALSE(window_->tab_strip()->tab(1).dirty);
}

TEST_F(MainWindowTest, SavingADocumentWhoseDirectoryWasDeletedMakesTheDirectoryAgain) {
    create_window(true);
    if (!window_) {
        return;
    }
    std::filesystem::create_directories(scratch_ / "dir");
    const auto x = write("dir/x.txt", "X");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(x.string())));
    type("!");
    json options = json::object();
    options["recursive"] = true;
    json remove = step("delete", scratch_ / "dir");
    remove["options"] = options;
    ASSERT_TRUE(run("anvil.docs.fileEdit", file_edit({remove})).get<bool>());
    ASSERT_FALSE(std::filesystem::exists(scratch_ / "dir"));
    answer_next_prompt(QMessageBox::Ok);
    window_->commands().execute("workbench.action.files.save");
    EXPECT_FALSE(prompt_shown_);
    EXPECT_EQ(platform::read_file(x).value_or("<unreadable>"), "!X");
    EXPECT_FALSE(window_->tab_strip()->tab(1).dirty);
}

TEST_F(MainWindowTest, AFileThatAnExtensionCreatesAndEditsIsADocumentForExtensionsNotATab) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto created = scratch_ / "made" / "new.txt";
    ASSERT_TRUE(run("anvil.docs.fileEdit", file_edit({step("create", created, {}, "abc"),
                                                      step("insert", created, {}, ">")}))
                    .get<bool>());
    EXPECT_EQ(*platform::read_file(created), "abc");
    const core::Uri uri = core::Uri::file(created);
    ASSERT_NE(window_->bridge().find(uri), nullptr);
    EXPECT_EQ(window_->bridge().find(uri)->text().to_string(), ">abc");
    EXPECT_EQ(window_->tab_strip()->count(), 1);
}

class TypingCostTest : public MainWindowTest {
protected:
    // Typing into a window with 500 tabs in four groups costs about as much as with one tab, with
    // the settings given. With `untitled`, it is typing on the first line of an untitled document,
    // which names the document anew with each key.
    void check_typing_cost(const std::string& settings, bool untitled = false);
};

TEST_F(TypingCostTest, TypingCostDoesNotGrowWithTheNumberOfTabs) {
    check_typing_cost("{}");
}

TEST_F(TypingCostTest, TypingCostDoesNotGrowWithTheNumberOfTabsInSingleTabMode) {
    check_typing_cost(R"j({"workbench.editor.showTabs": "single"})j");
}

TEST_F(TypingCostTest, TypingCostDoesNotGrowWithTheNumberOfTabsWithTheTabBarHidden) {
    check_typing_cost(R"j({"workbench.editor.showTabs": "none"})j");
}

TEST_F(TypingCostTest, TypingTheTitleOfAnUntitledDocumentDoesNotGrowWithTheNumberOfTabs) {
    check_typing_cost("{}", true);
}

void TypingCostTest::check_typing_cost(const std::string& settings, bool untitled) {
    settings_file_ = write("settings.json", settings);
    create_window();
    constexpr int keystrokes = 200;
    const auto time_typing = [&] {
        using clock = std::chrono::steady_clock;
        auto best = clock::duration::max();
        for (int round = 0; round < 5; ++round) {
            const auto start = clock::now();
            for (int i = 0; i < keystrokes; ++i) {
                if (untitled && i % 2 == 1) {
                    QTest::keyClick(window_->view(), Qt::Key_Backspace);
                } else {
                    type("x");
                }
            }
            best = std::min(best, clock::now() - start);
        }
        return best;
    };
    const auto one_tab = time_typing();

    // Four groups, with the 500 tabs spread over them.
    for (int i = 0; i < 3; ++i) {
        window_->commands().execute("workbench.action.splitEditor");
    }
    for (int i = 0; i < 499; ++i) {
        ASSERT_TRUE(window_->open_file(
            QString::fromStdString(write("tab" + std::to_string(i) + ".txt", "x").string())));
        window_->commands().execute("workbench.action.focusNextGroup");
    }
    ASSERT_EQ(window_->editor_area()->groups().size(), 4U);
    ASSERT_EQ(window_->open_document_count(), 500U);
    int tabs = 0;
    for (EditorGroupWidget* group : window_->editor_area()->groups()) {
        tabs += group->tabs()->count();
        EXPECT_GE(group->tabs()->count(), 100);
    }
    ASSERT_EQ(tabs, 500);
    if (untitled) {
        ASSERT_TRUE(window_->commands().execute("workbench.action.files.newUntitledFile"));
    }
    const auto many_tabs = time_typing();

    // Typing into the last tab costs about as much as typing into the only one. Laying out or
    // repainting the strip for every tab on every keystroke would cost many times as much.
    EXPECT_LT(many_tabs, one_tab * 5 + std::chrono::milliseconds(5))
        << "one tab: " << std::chrono::duration_cast<std::chrono::microseconds>(one_tab).count()
        << " us, 500 tabs in 4 groups: "
        << std::chrono::duration_cast<std::chrono::microseconds>(many_tabs).count() << " us";
}

// --- editor groups ---

namespace {

std::vector<QString> titles_of(EditorGroupWidget* group) {
    std::vector<QString> titles;
    for (int i = 0; i < group->tabs()->count(); ++i) {
        titles.push_back(group->tabs()->tab(i).title);
    }
    return titles;
}

} // namespace

TEST_F(MainWindowTest, SplitEditorAddsAnEmptyGroupToTheRightThatHasTheFocus) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    const auto first = window_->editor_layout().focused();
    window_->commands().execute("workbench.action.splitEditor");
    QApplication::processEvents();

    const auto ids = window_->editor_layout().group_ids();
    ASSERT_EQ(ids.size(), 2U);
    EXPECT_EQ(ids[0], first);
    EXPECT_EQ(window_->editor_layout().focused(), ids[1]);
    ASSERT_NE(window_->editor_area()->root_splitter(), nullptr);
    EXPECT_EQ(window_->editor_area()->root_splitter()->orientation(), Qt::Horizontal);
    EXPECT_EQ(window_->editor_area()->root_splitter()->count(), 2);

    EditorGroupWidget* left = window_->editor_area()->group(ids[0]);
    EditorGroupWidget* right = window_->editor_area()->group(ids[1]);
    EXPECT_EQ(titles_of(left), (std::vector<QString>{"Untitled-1", "a.txt"}));
    EXPECT_TRUE(titles_of(right).empty());
    EXPECT_TRUE(right->is_empty());
    EXPECT_FALSE(left->is_empty());
    EXPECT_TRUE(left->isVisible());
    EXPECT_TRUE(right->isVisible());
    EXPECT_LT(left->geometry().right(), right->geometry().left() + 2);
    EXPECT_EQ(right->view()->document(), nullptr);
}

TEST_F(MainWindowTest, AnEditInOneGroupReachesTheOtherViewOfTheDocument) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "one").string())));
    const auto first = window_->editor_layout().focused();
    // No command shows a document in two groups, but a restored layout can.
    ASSERT_TRUE(window_->editor_layout().split(first, anvil::workbench::Direction::right,
                                               anvil::workbench::SplitContent::copy_active));
    QApplication::processEvents();
    anvil::ui::EditorView* left = window_->editor_area()->group(first)->view();
    anvil::ui::EditorView* right = window_->view();
    ASSERT_NE(left, right);
    ASSERT_EQ(left->document(), right->document());
    ASSERT_EQ(left->verticalScrollBar()->maximum(), 0);
    QSignalSpy changes(left, &anvil::ui::EditorView::content_changed);
    for (int line = 0; line < 200; ++line) {
        QTest::keyClick(right, Qt::Key_Return);
    }
    EXPECT_EQ(changes.count(), 200);
    EXPECT_GT(left->verticalScrollBar()->maximum(), 0);
}

TEST_F(MainWindowTest, SplitEditorDownStacksTheGroups) {
    create_window();
    window_->commands().execute("workbench.action.splitEditorDown");
    QApplication::processEvents();
    ASSERT_NE(window_->editor_area()->root_splitter(), nullptr);
    EXPECT_EQ(window_->editor_area()->root_splitter()->orientation(), Qt::Vertical);
    const auto groups = window_->editor_area()->groups();
    ASSERT_EQ(groups.size(), 2U);
    EXPECT_LT(groups[0]->geometry().bottom(), groups[1]->geometry().top() + 2);
}

TEST_F(MainWindowTest, TheTwoGroupsSplitTheAreaEvenly) {
    create_window();
    window_->commands().execute("workbench.action.splitEditor");
    QApplication::processEvents();
    const auto groups = window_->editor_area()->groups();
    EXPECT_NEAR(groups[0]->width(), groups[1]->width(), 3);
    EXPECT_GT(groups[0]->width(), 100);
}

TEST_F(MainWindowTest, TheFocusedGroupReceivesFileOpens) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    const auto groups = window_->editor_area()->groups();
    EXPECT_EQ(titles_of(groups[0]), (std::vector<QString>{"Untitled-1", "a.txt"}));
    EXPECT_EQ(titles_of(groups[1]), (std::vector<QString>{"b.txt"}));
    EXPECT_FALSE(groups[1]->is_empty());
    EXPECT_EQ(current_text(), "B");
    EXPECT_EQ(window_->open_document_count(), 3U);

    window_->commands().execute("workbench.action.focusPreviousGroup");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    EXPECT_EQ(titles_of(groups[0]), (std::vector<QString>{"Untitled-1", "a.txt", "c.txt"}));
    EXPECT_EQ(titles_of(groups[1]), (std::vector<QString>{"b.txt"}));
}

TEST_F(MainWindowTest, TwoGroupsShowDifferentDocuments) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "AAA").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "BBB").string())));
    const auto groups = window_->editor_area()->groups();
    EXPECT_EQ(groups[0]->view()->document()->text().to_string(), "AAA");
    EXPECT_EQ(groups[1]->view()->document()->text().to_string(), "BBB");
    EXPECT_NE(groups[0]->view()->document(), groups[1]->view()->document());
}

TEST_F(MainWindowTest, OpeningADocumentThatIsOpenInAnotherGroupFocusesItThere) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    const auto first = window_->editor_layout().focused();
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_NE(window_->editor_layout().focused(), first);

    ASSERT_TRUE(window_->open_file(QString::fromStdString((scratch_ / "a.txt").string())));
    EXPECT_EQ(window_->editor_layout().focused(), first);
    EXPECT_EQ(current_text(), "A");
    const auto groups = window_->editor_area()->groups();
    EXPECT_EQ(titles_of(groups[1]), (std::vector<QString>{"b.txt"}));
    EXPECT_EQ(window_->open_document_count(), 3U);
}

TEST_F(MainWindowTest, ShowingTheDocumentOfAnotherGroupSwitchesItsTabToo) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString((scratch_ / "a.txt").string())));
    const auto groups = window_->editor_area()->groups();
    EXPECT_EQ(groups[0]->tabs()->current_index(), 1);
    EXPECT_EQ(groups[0]->view()->document()->text().to_string(), "A");
    EXPECT_EQ(window_->editor_layout().focused(), groups[0]->id());
}

TEST_F(MainWindowTest, TheFocusMovesBetweenGroupsWithTheCommandsAndWrapsAround) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    const auto ids = window_->editor_layout().group_ids();
    EXPECT_EQ(window_->editor_layout().focused(), ids[1]);
    EXPECT_TRUE(window_->view()->hasFocus());

    window_->commands().execute("workbench.action.focusNextGroup");
    EXPECT_EQ(window_->editor_layout().focused(), ids[0]);
    EXPECT_EQ(current_text(), "A");
    EXPECT_TRUE(window_->view()->hasFocus());
    window_->commands().execute("workbench.action.focusPreviousGroup");
    EXPECT_EQ(window_->editor_layout().focused(), ids[1]);
    EXPECT_EQ(current_text(), "B");
    window_->commands().execute("workbench.action.focusPreviousGroup");
    EXPECT_EQ(window_->editor_layout().focused(), ids[0]);
}

TEST_F(MainWindowTest, TheFocusedGroupHasTheActiveTabHighlight) {
    create_window();
    window_->commands().execute("workbench.action.splitEditor");
    const auto groups = window_->editor_area()->groups();
    EXPECT_FALSE(groups[0]->tabs()->focused());
    EXPECT_TRUE(groups[1]->tabs()->focused());
    window_->commands().execute("workbench.action.focusPreviousGroup");
    EXPECT_TRUE(groups[0]->tabs()->focused());
    EXPECT_FALSE(groups[1]->tabs()->focused());
}

TEST_F(MainWindowTest, ClickingInAnotherGroupFocusesIt) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    const auto first = window_->editor_layout().focused();
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    window_->editor_area()->group(first)->view()->setFocus();
    EXPECT_EQ(window_->editor_layout().focused(), first);
    EXPECT_EQ(current_text(), "A");
}

namespace {

// Everything the user does to drag a tab out of a group's strip.
struct TabDrag {
    TabStrip* strip;
    QPoint global(const QPoint& local) const {
        return strip->mapToGlobal(local);
    }
    void send(QEvent::Type type, const QPoint& global_position, Qt::MouseButton button,
              Qt::MouseButtons buttons) const {
        const QPoint local = strip->mapFromGlobal(global_position);
        QMouseEvent event(type, local, global_position, button, buttons, {});
        QApplication::sendEvent(strip, &event);
    }
    void begin(int index) const {
        send(QEvent::MouseButtonPress, global(strip->tab_rect(index).center() - QPoint(10, 0)),
             Qt::LeftButton, Qt::LeftButton);
    }
    void move_to(const QPoint& global_position) const {
        send(QEvent::MouseMove, global_position, Qt::NoButton, Qt::LeftButton);
    }
    void drop_at(const QPoint& global_position) const {
        move_to(global_position);
        send(QEvent::MouseButtonRelease, global_position, Qt::LeftButton, Qt::NoButton);
    }
};

} // namespace

TEST_F(MainWindowTest, DraggingATabOntoAnotherGroupsStripMovesItThereAtThatPosition) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    const auto groups = window_->editor_area()->groups();
    const TabDrag drag{groups[0]->tabs()};
    drag.begin(1);
    drag.drop_at(groups[1]->tabs()->mapToGlobal(QPoint(130, 10)));

    EXPECT_EQ(titles_of(groups[0]), (std::vector<QString>{"Untitled-1"}));
    EXPECT_EQ(titles_of(groups[1]), (std::vector<QString>{"b.txt", "a.txt", "c.txt"}));
    EXPECT_EQ(window_->editor_layout().focused(), groups[1]->id());
    EXPECT_EQ(current_text(), "A");
    EXPECT_EQ(groups[1]->tabs()->current_index(), 1);
    EXPECT_EQ(window_->open_document_count(), 4U);
}

TEST_F(MainWindowTest, DraggingATabOntoTheMiddleOfAnotherGroupAddsItAtTheEnd) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    const auto groups = window_->editor_area()->groups();
    const TabDrag drag{groups[0]->tabs()};
    drag.begin(0);
    drag.drop_at(groups[1]->mapToGlobal(QPoint(groups[1]->width() / 2, groups[1]->height() / 2)));
    EXPECT_EQ(titles_of(groups[0]), (std::vector<QString>{"a.txt"}));
    EXPECT_EQ(titles_of(groups[1]), (std::vector<QString>{"b.txt", "Untitled-1"}));
}

TEST_F(MainWindowTest, DraggingATabToTheEdgeOfAGroupSplitsItAndPutsTheTabInTheNewGroup) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    const auto before = window_->editor_area()->groups();
    const TabDrag drag{before[0]->tabs()};
    drag.begin(1);
    EditorGroupWidget* target = before[1];
    drag.drop_at(target->mapToGlobal(QPoint(target->width() - 10, target->height() / 2)));

    const auto groups = window_->editor_area()->groups();
    ASSERT_EQ(groups.size(), 3U);
    EXPECT_EQ(titles_of(groups[0]), (std::vector<QString>{"Untitled-1"}));
    EXPECT_EQ(titles_of(groups[1]), (std::vector<QString>{"b.txt", "c.txt"}));
    EXPECT_EQ(titles_of(groups[2]), (std::vector<QString>{"a.txt"}));
    EXPECT_EQ(window_->editor_layout().focused(), groups[2]->id());
    EXPECT_EQ(current_text(), "A");
    QApplication::processEvents();
    EXPECT_LT(groups[1]->geometry().right(), groups[2]->geometry().left() + 4);
}

TEST_F(MainWindowTest, DraggingATabToTheBottomEdgeOfItsOwnGroupSplitsThatGroupDown) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    EditorGroupWidget* group = window_->editor_area()->groups()[0];
    const TabDrag drag{group->tabs()};
    drag.begin(1);
    drag.drop_at(group->mapToGlobal(QPoint(group->width() / 2, group->height() - 10)));
    const auto groups = window_->editor_area()->groups();
    ASSERT_EQ(groups.size(), 2U);
    EXPECT_EQ(titles_of(groups[0]), (std::vector<QString>{"Untitled-1"}));
    EXPECT_EQ(titles_of(groups[1]), (std::vector<QString>{"a.txt"}));
    QApplication::processEvents();
    EXPECT_EQ(window_->editor_area()->root_splitter()->orientation(), Qt::Vertical);
}

TEST_F(MainWindowTest, DraggingTheLastTabOfAGroupToAnotherClosesTheGroup) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    const auto groups = window_->editor_area()->groups();
    const TabDrag drag{groups[1]->tabs()};
    drag.begin(0);
    drag.drop_at(groups[0]->tabs()->mapToGlobal(QPoint(10, 10)));
    EXPECT_EQ(window_->editor_area()->groups().size(), 1U);
    EXPECT_EQ(titles_of(window_->editor_area()->groups()[0]),
              (std::vector<QString>{"b.txt", "Untitled-1", "a.txt"}));
    EXPECT_EQ(current_text(), "B");
}

TEST_F(MainWindowTest, ADraggedTabKeepsItsDocumentAndNothingIsAsked) {
    create_window(false, true);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    type("!");
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    const auto groups = window_->editor_area()->groups();
    answer_next_prompt(QMessageBox::Cancel);
    const TabDrag drag{groups[0]->tabs()};
    drag.begin(1);
    drag.drop_at(groups[1]->tabs()->mapToGlobal(QPoint(300, 10)));
    EXPECT_FALSE(prompt_shown_);
    EXPECT_EQ(titles_of(groups[1]), (std::vector<QString>{"b.txt", "a.txt"}));
    EXPECT_EQ(current_text(), "!A");
    EXPECT_TRUE(window_->current_document()->is_dirty());
    EXPECT_TRUE(groups[1]->tabs()->tab(1).dirty);
}

TEST_F(MainWindowTest, EscapeKeepsADraggedTabWhereItWas) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    QApplication::processEvents();
    const auto groups = window_->editor_area()->groups();
    const TabDrag drag{groups[0]->tabs()};
    drag.begin(1);
    drag.move_to(groups[1]->mapToGlobal(QPoint(groups[1]->width() / 2, groups[1]->height() / 2)));
    EXPECT_FALSE(window_->editor_area()->drop_shade().isEmpty());
    QTest::keyClick(groups[0]->tabs(), Qt::Key_Escape);
    EXPECT_TRUE(window_->editor_area()->drop_shade().isEmpty());
    drag.send(QEvent::MouseButtonRelease,
              groups[1]->mapToGlobal(QPoint(groups[1]->width() / 2, groups[1]->height() / 2)),
              Qt::LeftButton, Qt::NoButton);
    EXPECT_EQ(titles_of(groups[0]), (std::vector<QString>{"Untitled-1", "a.txt"}));
    EXPECT_TRUE(titles_of(groups[1]).empty());
}

TEST_F(MainWindowTest, DroppingATabOutsideTheWindowChangesNothing) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    const auto groups = window_->editor_area()->groups();
    const TabDrag drag{groups[0]->tabs()};
    drag.begin(1);
    drag.drop_at(window_->mapToGlobal(QPoint(window_->width() + 400, window_->height() + 400)));
    EXPECT_EQ(titles_of(groups[0]), (std::vector<QString>{"Untitled-1", "a.txt"}));
    EXPECT_EQ(window_->editor_area()->groups().size(), 2U);
}

TEST_F(MainWindowTest, ADragAcrossGroupsRendersForReview) {
    create_window();
    ASSERT_TRUE(window_->open_file(
        QString::fromStdString(write("first.txt", "hello, world\nsecond line\n").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("other.txt", "other\n").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("right.txt", "right\n").string())));
    const auto groups = window_->editor_area()->groups();
    const TabDrag drag{groups[0]->tabs()};
    drag.begin(2);
    drag.move_to(groups[1]->mapToGlobal(QPoint(groups[1]->width() - 20, groups[1]->height() / 2)));
    QApplication::processEvents();
    const QImage image = window_->grab().toImage();
    EXPECT_GT(image.width(), 100);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/drag_tab_edge.png");
    }
    QTest::keyClick(groups[0]->tabs(), Qt::Key_Escape);
}

TEST_F(MainWindowTest, SelectingATabOfAnotherGroupFocusesThatGroup) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    const auto first = window_->editor_layout().focused();
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    TabStrip* strip = window_->editor_area()->group(first)->tabs();
    const QPoint at = strip->tab_rect(0).center() - QPoint(10, 0);
    QMouseEvent press(QEvent::MouseButtonPress, at, strip->mapToGlobal(at), Qt::LeftButton,
                      Qt::LeftButton, {});
    QApplication::sendEvent(strip, &press);
    QMouseEvent release(QEvent::MouseButtonRelease, at, strip->mapToGlobal(at), Qt::LeftButton,
                        Qt::NoButton, {});
    QApplication::sendEvent(strip, &release);
    EXPECT_EQ(window_->editor_layout().focused(), first);
    EXPECT_EQ(window_->current_uri().scheme, "untitled");
}

TEST_F(MainWindowTest, TheStatusBarFollowsTheCaretOfTheFocusedGroup) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc\ndef").string())));
    window_->view()->move(core::Motion::right);
    window_->view()->move(core::Motion::right);
    EXPECT_EQ(label_text("Ln "), "Ln 1, Col 3");
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "xyz").string())));
    EXPECT_EQ(label_text("Ln "), "Ln 1, Col 1");
    window_->commands().execute("workbench.action.focusPreviousGroup");
    EXPECT_EQ(label_text("Ln "), "Ln 1, Col 3");
    window_->editor_area()->groups()[1]->view()->move(core::Motion::down);
    EXPECT_EQ(label_text("Ln "), "Ln 1, Col 3");
}

TEST_F(MainWindowTest, TheTitleAndTheCommandsFollowTheFocusedGroup) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    EXPECT_TRUE(window_->windowTitle().contains("b.txt"));
    type("!");
    EXPECT_EQ(window_->editor_area()->groups()[1]->view()->document()->text().to_string(), "!B");
    EXPECT_EQ(window_->editor_area()->groups()[0]->view()->document()->text().to_string(), "A");
    window_->commands().execute("workbench.action.focusPreviousGroup");
    EXPECT_TRUE(window_->windowTitle().contains("a.txt"));
    EXPECT_FALSE(window_->isWindowModified());
    window_->commands().execute("workbench.action.focusNextGroup");
    EXPECT_TRUE(window_->isWindowModified());
    EXPECT_TRUE(window_->editor_area()->groups()[1]->tabs()->tab(0).dirty);
    EXPECT_FALSE(window_->editor_area()->groups()[0]->tabs()->tab(1).dirty);
}

TEST_F(MainWindowTest, TypingInOneGroupLeavesTheOthersAlone) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    type("1");
    window_->commands().execute("workbench.action.files.save");
    EXPECT_EQ(*platform::read_file(scratch_ / "b.txt"), "1B");
    EXPECT_EQ(*platform::read_file(scratch_ / "a.txt"), "A");
}

TEST_F(MainWindowTest, ClosingTheLastTabOfAGroupClosesTheGroup) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_EQ(window_->editor_area()->groups().size(), 2U);
    EXPECT_TRUE(window_->close_document(0));
    EXPECT_EQ(window_->editor_area()->groups().size(), 1U);
    EXPECT_EQ(window_->editor_area()->root_splitter(), nullptr);
    EXPECT_EQ(window_->open_document_count(), 2U);
    EXPECT_EQ(titles_of(window_->editor_area()->groups()[0]),
              (std::vector<QString>{"Untitled-1", "a.txt"}));
    EXPECT_EQ(window_->editor_layout().focused(), window_->editor_area()->groups()[0]->id());
    EXPECT_EQ(current_text(), "A");
}

TEST_F(MainWindowTest, CloseEditorGroupClosesTheGroupWithItsDocuments) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    window_->commands().execute("workbench.action.closeGroup");
    EXPECT_EQ(window_->editor_area()->groups().size(), 1U);
    EXPECT_EQ(window_->open_document_count(), 2U);
    EXPECT_EQ(current_text(), "A");
}

TEST_F(MainWindowTest, CloseEditorGroupAsksAboutUnsavedChangesAndCancelKeepsTheGroup) {
    create_window(false, true);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    type("!");
    answer_next_prompt(QMessageBox::Cancel);
    window_->commands().execute("workbench.action.closeGroup");
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(window_->editor_area()->groups().size(), 2U);
    EXPECT_EQ(window_->open_document_count(), 3U);

    answer_next_prompt(QMessageBox::Discard);
    window_->commands().execute("workbench.action.closeGroup");
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(window_->editor_area()->groups().size(), 1U);
    EXPECT_EQ(window_->open_document_count(), 2U);
    EXPECT_EQ(*platform::read_file(scratch_ / "b.txt"), "B");
}

TEST_F(MainWindowTest, TheOnlyGroupCannotBeClosed) {
    create_window();
    window_->commands().execute("workbench.action.closeGroup");
    EXPECT_EQ(window_->editor_area()->groups().size(), 1U);
    EXPECT_EQ(window_->open_document_count(), 1U);
}

TEST_F(MainWindowTest, ClosingTheLastDocumentOfAGroupBesideAnEmptyOneLeavesOneEmptyGroup) {
    create_window();
    window_->commands().execute("workbench.action.splitEditor");
    window_->commands().execute("workbench.action.focusPreviousGroup");
    EXPECT_TRUE(window_->close_document(0));
    expect_no_editor();
}

TEST_F(MainWindowTest, ClosingTheGroupThatHasTheOnlyDocumentLeavesTheEmptyOne) {
    create_window();
    window_->commands().execute("workbench.action.splitEditor");
    window_->commands().execute("workbench.action.focusPreviousGroup");
    window_->commands().execute("workbench.action.closeGroup");
    QApplication::processEvents();
    expect_no_editor();
}

TEST_F(MainWindowTest, AnEmptyFocusedGroupHasNoDocumentToCommandOrToShow) {
    create_window();
    window_->commands().execute("workbench.action.splitEditor");
    EXPECT_EQ(window_->windowTitle(), "Anvil");
    EXPECT_TRUE(label_text("Ln ").isEmpty());
    EXPECT_FALSE(window_->save());
    window_->commands().execute("workbench.action.closeActiveEditor");
    window_->commands().execute("actions.find");
    window_->commands().execute("undo");
    EXPECT_FALSE(window_->editor_area()->focused_group()->find_bar()->isVisible());
    EXPECT_EQ(window_->open_document_count(), 1U);
}

TEST_F(MainWindowTest, SplittingAGroupThatIsNotFocusedAddsTheGroupNextToIt) {
    create_window();
    window_->commands().execute("workbench.action.splitEditor");
    window_->commands().execute("workbench.action.focusPreviousGroup");
    window_->commands().execute("workbench.action.splitEditorDown");
    const auto ids = window_->editor_layout().group_ids();
    ASSERT_EQ(ids.size(), 3U);
    EXPECT_EQ(window_->editor_layout().focused(), ids[1]);
    QApplication::processEvents();
    const auto* root = window_->editor_area()->root_splitter();
    ASSERT_NE(root, nullptr);
    EXPECT_EQ(root->count(), 2);
    const auto* nested = qobject_cast<const QSplitter*>(root->widget(0));
    ASSERT_NE(nested, nullptr);
    EXPECT_EQ(nested->orientation(), Qt::Vertical);
}

TEST_F(MainWindowTest, MovingASplitterUpdatesTheRatiosOfTheLayout) {
    create_window();
    window_->commands().execute("workbench.action.splitEditor");
    QApplication::processEvents();
    QSplitter* splitter = window_->editor_area()->root_splitter();
    ASSERT_NE(splitter, nullptr);
    const int total = splitter->width();
    QSplitterHandle* handle = splitter->handle(1);
    const QPoint from = handle->rect().center();
    const QPoint to = from + QPoint(total / 4 - handle->mapTo(splitter, from).x(), 0);
    QMouseEvent press(QEvent::MouseButtonPress, from, handle->mapToGlobal(from), Qt::LeftButton,
                      Qt::LeftButton, {});
    QApplication::sendEvent(handle, &press);
    QMouseEvent move(QEvent::MouseMove, to, handle->mapToGlobal(to), Qt::NoButton, Qt::LeftButton,
                     {});
    QApplication::sendEvent(handle, &move);
    QMouseEvent release(QEvent::MouseButtonRelease, to, handle->mapToGlobal(to), Qt::LeftButton,
                        Qt::NoButton, {});
    QApplication::sendEvent(handle, &release);
    const auto& ratios = window_->editor_layout().root().ratios;
    ASSERT_EQ(ratios.size(), 2U);
    EXPECT_NEAR(ratios[0], 0.25, 0.03);
    EXPECT_NEAR(ratios[0] + ratios[1], 1.0, 1e-9);
}

TEST_F(MainWindowTest, TheSplitterStaysWhereTheUserLeavesItWhateverThePixel) {
    create_window();
    window_->commands().execute("workbench.action.splitEditor");
    QApplication::processEvents();
    QSplitter* splitter = window_->editor_area()->root_splitter();
    ASSERT_NE(splitter, nullptr);
    QSplitterHandle* handle = splitter->handle(1);
    const QPoint from = handle->rect().center();
    QMouseEvent press(QEvent::MouseButtonPress, from, handle->mapToGlobal(from), Qt::LeftButton,
                      Qt::LeftButton, {});
    QApplication::sendEvent(handle, &press);
    for (int x = 131; x < 700; x += 37) {
        const QPoint to(from.x() + x - handle->mapTo(splitter, from).x(), from.y());
        QMouseEvent move(QEvent::MouseMove, to, handle->mapToGlobal(to), Qt::NoButton,
                         Qt::LeftButton, {});
        QApplication::sendEvent(handle, &move);
        const QList<int> sizes = splitter->sizes();
        QApplication::processEvents();
        EXPECT_EQ(splitter->sizes(), sizes) << "at " << x;
    }
    QMouseEvent release(QEvent::MouseButtonRelease, from, handle->mapToGlobal(from), Qt::LeftButton,
                        Qt::NoButton, {});
    QApplication::sendEvent(handle, &release);
}

TEST_F(MainWindowTest, ChangingTheRatiosOfTheLayoutMovesTheSplitter) {
    create_window();
    window_->commands().execute("workbench.action.splitEditor");
    QApplication::processEvents();
    window_->editor_layout().set_ratios({}, {1, 3});
    QApplication::processEvents();
    const auto groups = window_->editor_area()->groups();
    EXPECT_NEAR(static_cast<double>(groups[0]->width()) / groups[1]->width(), 1.0 / 3.0, 0.05);
}

TEST_F(MainWindowTest, GroupsThatAreCreatedLaterGetTheSettings) {
    settings_file_ = write("settings.json", R"j({"editor.fontSize": 20})j");
    create_window();
    window_->commands().execute("workbench.action.splitEditor");
    const auto groups = window_->editor_area()->groups();
    EXPECT_EQ(groups[1]->view()->line_height(), groups[0]->view()->line_height());
    EXPECT_GT(groups[1]->view()->line_height(), 20);
}

TEST_F(MainWindowTest, SavingADocumentUnderANewNameRenamesItsTabInItsGroup) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "renamed.txt").string())));
    const auto groups = window_->editor_area()->groups();
    EXPECT_EQ(titles_of(groups[1]), (std::vector<QString>{"renamed.txt"}));
    EXPECT_EQ(titles_of(groups[0]), (std::vector<QString>{"Untitled-1", "a.txt"}));
    EXPECT_TRUE(window_->windowTitle().contains("renamed.txt"));
}

TEST_F(MainWindowTest, ASplitWindowRendersForReview) {
    create_window();
    ASSERT_TRUE(window_->open_file(
        QString::fromStdString(write("first.txt", "hello, world\nsecond line\n").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("other.txt", "other\n").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(
        QString::fromStdString(write("right.txt", "a document\nin the second group\n").string())));
    window_->commands().execute("workbench.action.splitEditorDown");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("below.txt", "below\n").string())));
    window_->commands().execute("workbench.action.focusPreviousGroup");
    QApplication::processEvents();
    const QImage image = window_->grab().toImage();
    EXPECT_GT(image.width(), 100);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/split_editors.png");
    }
}

// --- with the extension host ---

TEST_F(MainWindowTest, ExtensionsSeeTheShownDocument) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto path = write("a.txt", "hello\nworld");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    ASSERT_TRUE(window_->bridge().running());
    const json active = run("anvil.docs.active");
    EXPECT_EQ(active["text"], "hello\nworld");
    EXPECT_EQ(active["uri"], core::Uri::file(path).to_string());
}

TEST_F(MainWindowTest, TheActiveEditorOfExtensionsFollowsTheFocusedGroup) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto a = write("a.txt", "AAA");
    const auto b = write("b.txt", "BBB");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(b.string())));
    EXPECT_EQ(run("anvil.docs.active")["uri"], core::Uri::file(b).to_string());

    window_->commands().execute("workbench.action.focusPreviousGroup");
    ASSERT_TRUE(wait_until(
        [&] { return run("anvil.docs.active")["uri"] == core::Uri::file(a).to_string(); }));
    type("X");
    EXPECT_EQ(run("anvil.docs.active")["text"], "XAAA");

    window_->commands().execute("workbench.action.focusNextGroup");
    ASSERT_TRUE(wait_until(
        [&] { return run("anvil.docs.active")["uri"] == core::Uri::file(b).to_string(); }));
    EXPECT_EQ(run("anvil.docs.active")["text"], "BBB");
}

TEST_F(MainWindowTest, TypingInTheEditorReachesExtensions) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "hello").string())));
    type("X");
    const json active = run("anvil.docs.active");
    EXPECT_EQ(active["text"], "Xhello");
    EXPECT_TRUE(active["isDirty"].get<bool>());
    EXPECT_EQ(active["selections"], json::parse("[[0,1,0,1]]"));
}

TEST_F(MainWindowTest, EditsMadeByExtensionsAppearInTheEditor) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "world").string())));
    EXPECT_TRUE(run("anvil.docs.insert", json::array({"hello "})).get<bool>());
    EXPECT_EQ(current_text(), "hello world");
    EXPECT_TRUE(window_->isWindowModified());
    window_->view()->undo();
    EXPECT_EQ(current_text(), "world");
}

TEST_F(MainWindowTest, TheEditorRefreshesWhenAnExtensionChangesTheText) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "x").string())));
    ASSERT_EQ(window_->view()->verticalScrollBar()->maximum(), 0); // one line fits the viewport
    EXPECT_TRUE(run("anvil.docs.insert", json::array({std::string(400, '\n')})).get<bool>());
    // The view only learns the new size from the notification that an extension edited the text.
    EXPECT_GT(window_->view()->verticalScrollBar()->maximum(),
              300 * window_->view()->line_height());
}

TEST_F(MainWindowTest, ExtensionsCanAskTheWindowToShowAnotherDocument) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    const auto other = write("other.txt", "second file");
    run("anvil.docs.show", json::array({other.string()}));
    EXPECT_EQ(window_->current_uri().file_path(), other);
    EXPECT_EQ(current_text(), "second file");
    EXPECT_EQ(window_->open_document_count(), 3u);
}

TEST_F(MainWindowTest, SavingTheDocumentIsReportedToExtensions) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc").string())));
    type("!");
    ASSERT_TRUE(window_->save());
    ASSERT_TRUE(wait_until([&] { return !run("anvil.docs.active")["isDirty"].get<bool>(); }));
    EXPECT_EQ(run("anvil.docs.saves").size(), 1u);
}

TEST_F(MainWindowTest, SavingFromAnExtensionClearsTheModifiedMarkers) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto path = write("a.txt", "abc");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("!");
    ASSERT_TRUE(window_->isWindowModified());
    ASSERT_TRUE(window_->tab_strip()->tab(1).dirty);

    run("anvil.docs.save");
    EXPECT_EQ(*platform::read_file(path), "!abc");
    EXPECT_FALSE(window_->isWindowModified());
    EXPECT_EQ(window_->tab_strip()->tab(1).title, "a.txt");
    EXPECT_FALSE(window_->tab_strip()->tab(1).dirty);
}

TEST_F(MainWindowTest, ExtensionCommandsAreAvailableFromTheCommandList) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto ids = window_->bridge().host()->commands().command_ids();
    EXPECT_NE(std::find(ids.begin(), ids.end(), "anvil.docs.insert"), ids.end());
}

TEST_F(MainWindowTest, FindAndReplaceAreReachableFromTheEditMenuAndTheirShortcuts) {
    create_window();
    window_->activateWindow();
    EXPECT_TRUE(window_->find_bar()->isHidden());

    QTest::keyClick(window_->view(), Qt::Key_F, Qt::ControlModifier);
    EXPECT_FALSE(window_->find_bar()->isHidden());
    EXPECT_TRUE(window_->find_bar()->find_field()->hasFocus());
    EXPECT_FALSE(window_->find_bar()->replace_field()->isVisibleTo(window_->find_bar()));

    window_->find_bar()->close_bar();
    QTest::keyClick(window_->view(), Qt::Key_H, Qt::ControlModifier);
    EXPECT_TRUE(window_->find_bar()->replace_field()->isVisibleTo(window_->find_bar()));
}

TEST_F(MainWindowTest, TheFindBarFloatsOverTheEditorInTheColorsOfTheTheme) {
    create_window();
    window_->resize(900, 400);
    window_->show();
    QApplication::processEvents();
    type("find me, find me\nfind me");
    const QRect view = window_->view()->geometry();
    window_->find_bar()->open(true);
    window_->find_bar()->find_field()->setText("find");
    QApplication::processEvents();
    EXPECT_EQ(window_->view()->geometry(), view);
    const QRect bar = window_->find_bar()->geometry();
    EXPECT_EQ(bar.top(), view.top() + 4);
    EXPECT_EQ(bar.right() + 1, view.right() + 1 - 2 * ui::ScrollBar::editor_vertical_width);
    EXPECT_LT(window_->tab_strip()->geometry().bottom(), bar.top());
    EXPECT_EQ(window_->find_bar()->grab().toImage().pixelColor(23, 16), QColor("#202122"));
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/find_widget_dark.png");
        window_->find_bar()->find_field()->setText("nothing like it");
        window_->find_bar()->regex_button()->click();
        QApplication::processEvents();
        window_->grab().save(QString::fromUtf8(directory) + "/find_widget_no_results.png");
        window_->find_bar()->regex_button()->click();
        window_->find_bar()->find_field()->setText("find");
        for (const char* theme : {"Light 2026", "Dark High Contrast"}) {
            window_->change_setting("workbench.colorTheme", theme, "Theme");
            QApplication::processEvents();
            window_->grab().save(QString::fromUtf8(directory) + "/find_widget_" +
                                 QString(theme).replace(' ', '_') + ".png");
        }
    }
}

TEST_F(MainWindowTest, FindNextAndPreviousWorkFromTheMenuShortcuts) {
    create_window();
    window_->activateWindow();
    window_->view()->setFocus();
    type("a b a b");
    window_->find_bar()->open();
    window_->find_bar()->find_field()->clear();
    window_->find_bar()->find_field()->setText("b");
    ASSERT_EQ(window_->current_document()->selections().primary(), (core::Selection{2, 3}));

    QTest::keyClick(window_->view(), Qt::Key_F3);
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{6, 7}));
    QTest::keyClick(window_->view(), Qt::Key_F3, Qt::ShiftModifier);
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{2, 3}));
}

TEST_F(MainWindowTest, SwitchingTabsSearchesTheNewDocument) {
    create_window();
    const auto path = write("b.txt", "x x x x");
    window_->find_bar()->open();
    window_->find_bar()->find_field()->setText("x");
    ASSERT_EQ(window_->find_bar()->match_count(), 0u);

    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    EXPECT_EQ(window_->find_bar()->match_count(), 4u);
    click_tab(0);
    EXPECT_EQ(window_->find_bar()->match_count(), 0u);
}

TEST_F(MainWindowTest, ReplacingMarksTheDocumentModifiedAndReachesTheTab) {
    create_window();
    const auto path = write("c.txt", "one two one");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    ASSERT_FALSE(window_->isWindowModified());
    window_->find_bar()->open(true);
    window_->find_bar()->find_field()->setText("one");
    window_->find_bar()->replace_field()->setText("1");
    window_->find_bar()->replace_all();
    EXPECT_EQ(window_->current_document()->text().to_string(), "1 two 1");
    EXPECT_TRUE(window_->isWindowModified());
    EXPECT_TRUE(window_->tab_strip()->tab(1).dirty);
    EXPECT_EQ(window_->tab_strip()->tab(1).title, "c.txt");
}

TEST_F(MainWindowTest, CtrlFSeedsTheFindFieldFromTheEditor) {
    create_window();
    window_->activateWindow();
    window_->view()->setFocus();
    type("hello world");
    window_->view()->select_range({6, 6});

    QTest::keyClick(window_->view(), Qt::Key_F, Qt::ControlModifier);
    EXPECT_EQ(window_->find_bar()->find_field()->text(), "world");
    EXPECT_EQ(window_->find_bar()->status(), "? of 1");
}

namespace {

Qt::KeyboardModifiers option_modifiers() {
#ifdef Q_OS_MACOS
    return Qt::ControlModifier | Qt::AltModifier;
#else
    return Qt::AltModifier;
#endif
}

} // namespace

TEST_F(MainWindowTest, TheOptionShortcutsWorkFromTheEditorWhileTheBarIsOpen) {
    create_window();
    window_->activateWindow();
    window_->find_bar()->open();
    window_->view()->setFocus();
    QApplication::processEvents();
    auto* bar = window_->find_bar();

    QTest::keyClick(window_->view(), Qt::Key_C, option_modifiers());
    EXPECT_TRUE(bar->match_case_button()->isChecked());
    QTest::keyClick(window_->view(), Qt::Key_W, option_modifiers());
    EXPECT_TRUE(bar->whole_word_button()->isChecked());
    QTest::keyClick(window_->view(), Qt::Key_R, option_modifiers());
    EXPECT_TRUE(bar->regex_button()->isChecked());
    EXPECT_EQ(QApplication::activePopupWidget(), nullptr);

    QTest::keyClick(window_->view(), Qt::Key_C, option_modifiers());
    EXPECT_FALSE(bar->match_case_button()->isChecked());
}

TEST_F(MainWindowTest, TheOptionShortcutsWorkFromTheFindFieldToo) {
    create_window();
    window_->activateWindow();
    window_->find_bar()->open();
    QApplication::processEvents();
    QTest::keyClick(window_->find_bar()->find_field(), Qt::Key_C, option_modifiers());
    EXPECT_TRUE(window_->find_bar()->match_case_button()->isChecked());
}

TEST_F(MainWindowTest, TheOptionShortcutsDoNothingWhileTheBarIsClosed) {
    create_window();
    window_->activateWindow();
    window_->view()->setFocus();
    QApplication::processEvents();
    ASSERT_TRUE(window_->find_bar()->isHidden());
    for (const Qt::Key key : {Qt::Key_C, Qt::Key_W, Qt::Key_R, Qt::Key_L}) {
        QTest::keyClick(window_->view(), key, option_modifiers());
    }
    EXPECT_FALSE(window_->find_bar()->match_case_button()->isChecked());
    EXPECT_FALSE(window_->find_bar()->whole_word_button()->isChecked());
    EXPECT_FALSE(window_->find_bar()->regex_button()->isChecked());
    EXPECT_EQ(QApplication::activePopupWidget(), nullptr);
}

TEST_F(MainWindowTest, TheOptionShortcutsActOnTheFindBarOfTheActiveGroup) {
    create_window();
    window_->show();
    window_->activateWindow();
    QApplication::processEvents();
    type("abc abc");
    window_->find_bar()->open();
    ui::FindBar* first = window_->find_bar();
    ui::EditorView* first_view = window_->view();
    window_->commands().execute("workbench.action.splitEditor");
    window_->commands().execute("workbench.action.files.newUntitledFile");
    QApplication::processEvents();
    type("abc abc");
    window_->find_bar()->open();
    ui::FindBar* second = window_->find_bar();
    ui::EditorView* second_view = window_->view();
    ASSERT_NE(first, second);
    ASSERT_NE(first_view, second_view);
    ASSERT_TRUE(second_view->document());
    second_view->select_range({0, 3});

    // Whether Match Case, Match Whole Word, Use Regular Expression and Find in Selection are on.
    const auto options = [](ui::FindBar* bar) {
        return std::vector<bool>{
            bar->match_case_button()->isChecked(), bar->whole_word_button()->isChecked(),
            bar->regex_button()->isChecked(), bar->selection_button()->isChecked()};
    };
    const auto press_all = [](QWidget* from) {
        from->setFocus();
        QApplication::processEvents();
        for (const Qt::Key key : {Qt::Key_C, Qt::Key_W, Qt::Key_R, Qt::Key_L}) {
            QTest::keyClick(from, key, option_modifiers());
        }
    };
    const std::vector<bool> on(4, true);
    const std::vector<bool> off(4, false);

    press_all(second->find_field());
    EXPECT_EQ(options(second), on);
    EXPECT_EQ(options(first), off);
    press_all(second_view);
    EXPECT_EQ(options(second), off);
    EXPECT_EQ(options(first), off);

    first_view->setFocus();
    first_view->select_range({0, 3});
    press_all(first_view);
    EXPECT_EQ(options(first), on);
    EXPECT_EQ(options(second), off);
    press_all(first->find_field());
    EXPECT_EQ(options(first), off);
    EXPECT_EQ(options(second), off);

    // The editor of a group without the bar does not reach the bar of another group.
    second->close_bar();
    second_view->select_range({0, 3});
    press_all(second_view);
    EXPECT_EQ(options(first), off);
    EXPECT_EQ(options(second), off);

    // A bar that is opened again has its keys again.
    second->open();
    press_all(second_view);
    EXPECT_EQ(options(second), on);
    EXPECT_EQ(options(first), off);
    EXPECT_EQ(QApplication::activePopupWidget(), nullptr);

    // A group goes away with its bar open.
    window_->commands().execute("workbench.action.closeGroup");
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    press_all(first_view);
    EXPECT_EQ(options(first), on);
}

TEST_F(MainWindowTest, TheArrowsInTheFindFieldsRecallAndLeaveTheEditorAlone) {
    create_window();
    window_->show();
    window_->activateWindow();
    QApplication::processEvents();
    window_->view()->replace_ranges({{0, 0, "one\ntwo\nthree"}});
    window_->view()->select_range({5, 5});
    ui::FindBar* bar = window_->find_bar();
    bar->open(true);
    bar->find_field()->setText("one");
    QTest::keyClick(bar->find_field(), Qt::Key_Return);
    bar->find_field()->setText("two");
    QTest::keyClick(bar->find_field(), Qt::Key_Return);
    window_->view()->select_range({5, 5});
    const std::string text = current_text();

    bar->find_field()->setFocus();
    QTest::keyClick(bar->find_field(), Qt::Key_Up);
    EXPECT_EQ(bar->find_field()->text(), "one");
    QTest::keyClick(bar->find_field(), Qt::Key_Down);
    EXPECT_EQ(bar->find_field()->text(), "two");
    bar->replace_field()->setFocus();
    for (QLineEdit* field : {bar->find_field(), bar->replace_field()}) {
        for (const Qt::Key key : {Qt::Key_Up, Qt::Key_Down}) {
            for (const Qt::KeyboardModifier held : {Qt::NoModifier, Qt::AltModifier}) {
                field->setFocus();
                QTest::keyClick(field, key, held);
            }
        }
    }
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{5, 5}));
    EXPECT_EQ(current_text(), text);

    // Each split has a bar, and they share the history of the window.
    window_->commands().execute("workbench.action.splitEditor");
    window_->commands().execute("workbench.action.files.newUntitledFile");
    QApplication::processEvents();
    ui::FindBar* other = window_->find_bar();
    ASSERT_NE(other, bar);
    other->open();
    other->find_field()->clear();
    other->find_field()->setFocus();
    QTest::keyClick(other->find_field(), Qt::Key_Up);
    EXPECT_EQ(other->find_field()->text(), "two");
}

// A shortcut that is also a menu mnemonic is ambiguous, and Qt then triggers neither.
TEST_F(MainWindowTest, NoMenuUsesAnOptionShortcutAsItsMnemonic) {
    create_window();
    for (const QAction* menu : window_->menu_bar()->actions()) {
        const QKeySequence mnemonic = QKeySequence::mnemonic(menu->text());
        for (const Qt::Key key : {Qt::Key_C, Qt::Key_W, Qt::Key_R, Qt::Key_L}) {
            EXPECT_NE(mnemonic, QKeySequence(Qt::ALT | key)) << menu->text().toStdString();
        }
    }
}

// --- settings ---

TEST_F(MainWindowTest, WithoutASettingsFileTheEditorUsesTheDefaults) {
    settings_file_ = scratch_ / "settings.json";
    create_window();
    EXPECT_EQ(window_->view()->font().pixelSize(), platform::editor_defaults().font_size);
    EXPECT_EQ(window_->current_document()->line_ending(), core::LineEnding::lf);
    EXPECT_FALSE(std::filesystem::exists(settings_file_));
}

TEST_F(MainWindowTest, TheSettingsFileDrivesTheEditorAtStartup) {
    settings_file_ = write("settings.json", R"j({
        // VS Code's key names
        "editor.fontSize": 22,
        "editor.tabSize": 3,
        "editor.insertSpaces": true,
        "files.eol": "\r\n",
    })j");
    create_window();
    EXPECT_EQ(window_->view()->font().pixelSize(), 22);
    EXPECT_EQ(window_->current_document()->line_ending(), core::LineEnding::crlf);
    QKeyEvent press(QEvent::KeyPress, Qt::Key_Tab, Qt::NoModifier);
    QApplication::sendEvent(window_->view(), &press);
    EXPECT_EQ(current_text(), "   ");
}

TEST_F(MainWindowTest, ChangeSettingEditsTheFileAndTheWindowFollowsAtOnce) {
    settings_file_ = write("settings.json", "{\n    // my size\n    \"editor.fontSize\": 14\n}\n");
    create_window();
    EXPECT_EQ(window_->view()->font().pixelSize(), 14);

    const auto result = window_->change_setting("editor.fontSize", 20, "Font Size");
    EXPECT_EQ(result.outcome, ui::SettingsStore::ChangeResult::Outcome::written);
    EXPECT_EQ(*platform::read_file(settings_file_),
              "{\n    // my size\n    \"editor.fontSize\": 20\n}\n");
    EXPECT_EQ(window_->view()->font().pixelSize(), 20);
    EXPECT_EQ(window_->status_bar().message(), "");
}

TEST_F(MainWindowTest, ChangeSettingSaysWhyWhenTheFileHasASyntaxError) {
    const std::string broken = "{\n    \"editor.tabSize\": 2,\n    \"a\": \n}\n";
    settings_file_ = write("settings.json", broken);
    create_window();

    const auto result = window_->change_setting("editor.fontSize", 22, "Font Size");
    EXPECT_EQ(result.outcome, ui::SettingsStore::ChangeResult::Outcome::session);
    EXPECT_EQ(*platform::read_file(settings_file_), broken);
    EXPECT_EQ(window_->view()->font().pixelSize(), 22);
    const QString message = window_->status_bar().message();
    EXPECT_TRUE(
        message.startsWith("Font Size is changed for this session only: settings.json: line 4"))
        << message.toStdString();
}

TEST_F(MainWindowTest, ChangeSettingNamesTheKeyWithoutADescription) {
    create_window();
    settings_file_.clear();
    const auto result = window_->change_setting("editor.fontSize", 22);
    EXPECT_EQ(result.outcome, ui::SettingsStore::ChangeResult::Outcome::session);
    EXPECT_EQ(window_->status_bar().message(),
              "editor.fontSize is changed for this session only: there is no settings file");
}

TEST_F(MainWindowTest, ChangeSettingRejectsAValueThatIsNotValid) {
    settings_file_ = write("settings.json", R"j({"editor.fontSize": 14})j");
    create_window();
    const auto result = window_->change_setting("editor.fontSize", "big", "Font Size");
    EXPECT_EQ(result.outcome, ui::SettingsStore::ChangeResult::Outcome::rejected);
    EXPECT_TRUE(window_->status_bar().message().startsWith("Font Size was not changed: "));
    EXPECT_EQ(window_->view()->font().pixelSize(), 14);
    EXPECT_EQ(*platform::read_file(settings_file_), R"j({"editor.fontSize": 14})j");
}

TEST_F(MainWindowTest, ChangeSettingDoesNotWriteOverASettingsFileOpenWithUnsavedChanges) {
    settings_file_ = write("settings.json", "{\n    \"editor.fontSize\": 14\n}\n");
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(settings_file_.string())));
    // The line first: Enter inside a line comment goes on with the comment.
    QTest::keyClick(window_->view(), Qt::Key_Return);
    QTest::keyClick(window_->view(), Qt::Key_Up);
    type("// my settings");
    ASSERT_TRUE(window_->current_document()->is_dirty());

    const auto result = window_->change_setting("editor.fontSize", 20, "Font Size");
    EXPECT_EQ(result.outcome, ui::SettingsStore::ChangeResult::Outcome::session);
    EXPECT_EQ(result.reason, "settings.json has unsaved changes in an editor");
    EXPECT_EQ(*platform::read_file(settings_file_), "{\n    \"editor.fontSize\": 14\n}\n");
    EXPECT_TRUE(window_->status_bar().message().contains("unsaved changes"));

    // Once the tab is saved, a change goes to the file again.
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(window_->change_setting("editor.fontSize", 18).outcome,
              ui::SettingsStore::ChangeResult::Outcome::written);
    EXPECT_EQ(*platform::read_file(settings_file_),
              "// my settings\n{\n    \"editor.fontSize\": 18\n}\n");
}

TEST_F(MainWindowTest, ChangingTheFileChangesTheMetricsWithoutARestartAndKeepsTheCaret) {
    settings_file_ = write("settings.json", R"j({"editor.fontSize": 14})j");
    create_window();
    type("hello");
    const int height = window_->view()->line_height();
    const int width = window_->view()->char_width();
    const auto selections = window_->current_document()->selections();

    write("settings.json", R"j({"editor.fontSize": 30})j");
    ASSERT_TRUE(wait_until([&] { return window_->view()->line_height() != height; }));
    EXPECT_GT(window_->view()->line_height(), height);
    EXPECT_GT(window_->view()->char_width(), width);
    EXPECT_EQ(window_->current_document()->selections(), selections);
    EXPECT_EQ(current_text(), "hello");
}

TEST_F(MainWindowTest, ACorruptFileKeepsThePreviousValuesAndReportsOnceInTheStatusBar) {
    settings_file_ = write("settings.json", R"j({"editor.fontSize": 20})j");
    auto logger = std::make_shared<core::RecordingLogger>();
    ui::MainWindowOptions options;
    options.settings_file = settings_file_;
    options.logger = logger;
    window_ = std::make_unique<MainWindow>(std::move(options));
    window_->show();
    QSignalSpy failures(&window_->settings(), &ui::SettingsStore::load_failed);
    ASSERT_EQ(window_->view()->font().pixelSize(), 20);

    write("settings.json", "{ \"editor.fontSize\": 40,, }");
    ASSERT_TRUE(wait_until([&] { return failures.count() == 1; }));
    EXPECT_EQ(window_->view()->font().pixelSize(), 20);
    const QString shown = window_->status_bar().message();
    EXPECT_TRUE(shown.contains("line 1, column 25")) << shown.toStdString();
    EXPECT_TRUE(logger->contains(core::LogLevel::error, "line 1, column 25", "settings"));

    window_->status_bar().clear_message();
    write("settings.json", "{ \"editor.fontSize\": 40,, }");
    QTest::qWait(400);
    EXPECT_EQ(failures.count(), 1);
    EXPECT_TRUE(window_->status_bar().message().isEmpty());
    EXPECT_EQ(window_->view()->font().pixelSize(), 20);
}

TEST_F(MainWindowTest, AWronglyTypedValueKeepsThePreviousValuesAndNamesTheKey) {
    settings_file_ = write("settings.json", R"j({"editor.fontSize": 20, "editor.tabSize": 2})j");
    create_window();
    write("settings.json", R"j({"editor.fontSize": 40, "editor.tabSize": "wide"})j");
    ASSERT_TRUE(
        wait_until([&] { return window_->status_bar().message().contains("editor.tabSize"); }));
    EXPECT_EQ(window_->view()->font().pixelSize(), 20);
}

TEST_F(MainWindowTest, TheEditorStartsWhenTheSettingsFileIsCorrupt) {
    settings_file_ = write("settings.json", "not json at all");
    create_window();
    EXPECT_EQ(window_->view()->font().pixelSize(), platform::editor_defaults().font_size);
    EXPECT_TRUE(window_->status_bar().message().contains("settings.json"));
    type("still works");
    EXPECT_EQ(current_text(), "still works");
}

TEST_F(MainWindowTest, NewUntitledDocumentsTakeTheirLineEndingFromTheSettings) {
    settings_file_ = write("settings.json", R"j({"files.eol": "\r\n"})j");
    create_window();
    ASSERT_EQ(window_->current_document()->line_ending(), core::LineEnding::crlf);

    write("settings.json", R"j({"files.eol": "\n"})j");
    ASSERT_TRUE(wait_until(
        [&] { return window_->settings().editor().line_ending == core::LineEnding::lf; }));
    ASSERT_TRUE(window_->close_document(0));
    new_untitled();
    EXPECT_EQ(window_->current_document()->line_ending(), core::LineEnding::lf);
}

TEST_F(MainWindowTest, OpenedFilesKeepTheirOwnLineEndingWhateverTheSetting) {
    settings_file_ = write("settings.json", R"j({"files.eol": "\r\n"})j");
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("lf.txt", "a\nb\n").string())));
    EXPECT_EQ(window_->current_document()->line_ending(), core::LineEnding::lf);
}

TEST_F(MainWindowTest, ExtensionsSeeTheTabSizeAndInsertSpacesFromTheSettings) {
    settings_file_ =
        write("settings.json", R"j({"editor.tabSize": 2, "editor.insertSpaces": false})j");
    create_window(true);
    json active = run("anvil.docs.active");
    ASSERT_TRUE(active.contains("options")) << active.dump();
    EXPECT_EQ(active["options"]["tabSize"], 2);
    EXPECT_EQ(active["options"]["insertSpaces"], false);

    write("settings.json", R"j({"editor.tabSize": 6, "editor.insertSpaces": true})j");
    ASSERT_TRUE(wait_until([&] { return run("anvil.docs.active")["options"]["tabSize"] == 6; }));
    EXPECT_EQ(run("anvil.docs.active")["options"]["insertSpaces"], true);
}

TEST_F(MainWindowTest, TheEditorsOperationsAreCommandsWithVsCodeIds) {
    create_window();
    const std::vector<std::string> ids = {"undo",
                                          "redo",
                                          "cursorLeft",
                                          "cursorRight",
                                          "cursorUp",
                                          "cursorDown",
                                          "cursorHome",
                                          "cursorEnd",
                                          "deleteLeft",
                                          "deleteRight",
                                          "deleteWordLeft",
                                          "deleteWordRight",
                                          "tab",
                                          "outdent",
                                          "editor.action.indentLines",
                                          "editor.action.outdentLines",
                                          "editor.action.selectAll",
                                          "editor.action.clipboardCopyAction",
                                          "editor.action.clipboardCutAction",
                                          "editor.action.clipboardPasteAction",
                                          "workbench.action.quickOpen",
                                          "workbench.action.files.save",
                                          "workbench.action.files.saveAs",
                                          "workbench.action.editor.changeLanguageMode",
                                          "saveAll",
                                          "workbench.action.files.revert",
                                          "workbench.action.files.openFile",
                                          "workbench.action.toggleAutoSave",
                                          "workbench.action.editorLayoutSingle",
                                          "workbench.actions.view.problems",
                                          "workbench.actions.view.toggleProblems",
                                          "workbench.action.editorLayoutTwoColumns",
                                          "workbench.action.editorLayoutThreeColumns",
                                          "workbench.action.editorLayoutTwoRows",
                                          "workbench.action.editorLayoutThreeRows",
                                          "workbench.action.editorLayoutTwoByTwoGrid",
                                          "workbench.action.editorLayoutTwoRowsRight",
                                          "workbench.action.editorLayoutTwoColumnsBottom",
                                          "workbench.action.toggleEditorGroupLayout",
                                          "workbench.action.keepEditor",
                                          "workbench.action.pinEditor",
                                          "workbench.action.unpinEditor",
                                          "workbench.action.nextEditor",
                                          "workbench.action.previousEditor",
                                          "workbench.action.nextEditorInGroup",
                                          "workbench.action.previousEditorInGroup",
                                          "workbench.action.openNextRecentlyUsedEditor",
                                          "workbench.action.openPreviousRecentlyUsedEditor",
                                          "workbench.action.openNextRecentlyUsedEditorInGroup",
                                          "workbench.action.openPreviousRecentlyUsedEditorInGroup",
                                          "workbench.action.focusFirstEditorGroup",
                                          "workbench.action.focusSecondEditorGroup",
                                          "workbench.action.focusThirdEditorGroup",
                                          "workbench.action.focusFourthEditorGroup",
                                          "workbench.action.focusFifthEditorGroup",
                                          "workbench.action.focusSixthEditorGroup",
                                          "workbench.action.focusSeventhEditorGroup",
                                          "workbench.action.focusEighthEditorGroup",
                                          "workbench.action.focusLeftGroup",
                                          "workbench.action.focusRightGroup",
                                          "workbench.action.focusAboveGroup",
                                          "workbench.action.focusBelowGroup",
                                          "editor.action.insertCursorAbove",
                                          "editor.action.insertCursorBelow",
                                          "editor.action.insertCursorAtEndOfEachLineSelected",
                                          "editor.action.addSelectionToPreviousFindMatch",
                                          "editor.action.copyLinesUpAction",
                                          "editor.action.copyLinesDownAction",
                                          "editor.action.moveLinesUpAction",
                                          "editor.action.moveLinesDownAction",
                                          "editor.action.duplicateSelection",
                                          "editor.action.deleteLines",
                                          "editor.action.insertLineAfter",
                                          "editor.action.insertLineBefore",
                                          "editor.action.joinLines",
                                          "editor.action.sortLinesAscending",
                                          "editor.action.sortLinesDescending",
                                          "workbench.action.toggleMultiCursorModifier",
                                          "editor.action.toggleColumnSelection",
                                          "editor.action.renderWhitespace.none",
                                          "editor.action.renderWhitespace.boundary",
                                          "editor.action.renderWhitespace.selection",
                                          "editor.action.renderWhitespace.trailing",
                                          "editor.action.renderWhitespace.all",
                                          "editor.action.toggleRenderControlCharacter",
                                          "editor.action.toggleWordWrap",
                                          "workbench.view.explorer",
                                          "workbench.action.closeActiveEditor",
                                          "actions.find",
                                          "editor.action.nextMatchFindAction",
                                          "editor.action.previousMatchFindAction",
                                          "editor.action.startFindReplaceAction",
                                          "workbench.action.showCommands",
                                          "workbench.action.toggleSidebarVisibility",
                                          "workbench.action.togglePanel",
                                          "workbench.action.toggleActivityBarVisibility",
                                          "workbench.action.navigateBack",
                                          "workbench.action.navigateForward",
                                          "workbench.action.navigateToLastEditLocation",
                                          "workbench.action.reopenClosedEditor",
                                          "workbench.action.selectTheme",
                                          "workbench.action.newWindow",
                                          "workbench.action.gotoLine",
                                          "editor.action.revealDefinition",
                                          "workbench.action.gotoSymbol",
                                          "editor.action.triggerSuggest",
                                          "editor.action.showHover",
                                          "editor.action.hideHover",
                                          "jumpToNextSnippetPlaceholder",
                                          "jumpToPrevSnippetPlaceholder",
                                          "leaveSnippet",
                                          "acceptSelectedSuggestion",
                                          "hideSuggestWidget",
                                          "selectNextSuggestion",
                                          "selectPrevSuggestion",
                                          "selectNextPageSuggestion",
                                          "selectPrevPageSuggestion",
                                          "selectFirstSuggestion",
                                          "selectLastSuggestion",
                                          "editor.action.jumpToBracket",
                                          "editor.action.smartSelect.expand",
                                          "editor.action.smartSelect.shrink",
                                          "workbench.action.openSettings",
                                          "workbench.action.openSettingsJson",
                                          "workbench.action.openGlobalKeybindings",
                                          "workbench.action.openGlobalKeybindingsFile",
                                          "workbench.action.activityBarLocation.default",
                                          "workbench.action.activityBarLocation.hide",
                                          "workbench.action.toggleStatusbarVisibility",
                                          "workbench.action.toggleSidebarPosition",
                                          "workbench.action.positionPanelTop",
                                          "workbench.action.positionPanelLeft",
                                          "workbench.action.positionPanelRight",
                                          "workbench.action.positionPanelBottom",
                                          "workbench.action.toggleMaximizedPanel",
                                          "workbench.action.splitEditor",
                                          "workbench.action.splitEditorRight",
                                          "workbench.action.splitEditorDown",
                                          "workbench.action.splitEditorLeft",
                                          "workbench.action.splitEditorUp",
                                          "workbench.action.focusNextGroup",
                                          "workbench.action.focusPreviousGroup",
                                          "workbench.action.closeGroup",
                                          "workbench.action.files.newUntitledFile",
                                          "workbench.action.files.openFolder",
                                          "workbench.action.closeFolder",
                                          "explorer.newFile",
                                          "explorer.newFolder",
                                          "renameFile",
                                          "moveFileToTrash",
                                          "deleteFile",
                                          "revealFileInOS",
                                          "workbench.action.quit",
                                          "workbench.action.closeWindow",
                                          "workbench.action.toggleFullScreen",
                                          "workbench.action.toggleZenMode",
                                          "workbench.action.exitZenMode",
                                          "workbench.action.toggleCenteredLayout",
                                          "editor.action.commentLine",
                                          "editor.action.addCommentLine",
                                          "editor.action.removeCommentLine",
                                          "editor.action.blockComment",
                                          "workbench.action.openDocumentationUrl",
                                          "workbench.action.openIssueReporter",
                                          "workbench.action.openLicenseUrl",
                                          "workbench.action.showAboutDialog",
                                          "workbench.action.keybindingsReference",
                                          "workbench.action.zoomIn",
                                          "workbench.action.zoomOut",
                                          "workbench.action.zoomReset",
                                          "workbench.action.showMultipleEditorTabs",
                                          "workbench.action.showEditorTab",
                                          "workbench.action.hideEditorTabs",
                                          "workbench.action.zenShowMultipleEditorTabs",
                                          "workbench.action.zenShowEditorTab",
                                          "workbench.action.zenHideEditorTabs",
                                          "editor.action.addSelectionToNextFindMatch",
                                          "editor.action.selectHighlights",
                                          "editor.action.selectAllMatches",
                                          "editor.action.changeAll",
                                          "editor.action.showContextMenu",
                                          "setContext"};
    for (const std::string& id : ids) {
        const auto* command = window_->commands().find(id);
        ASSERT_NE(command, nullptr) << id;
        EXPECT_FALSE(command->title.empty()) << id;
    }
    EXPECT_EQ(window_->commands().commands().size(), ids.size());
}

TEST_F(MainWindowTest, UndoAndRedoCommandsChangeTheText) {
    create_window();
    type("ab");
    window_->commands().execute("undo");
    EXPECT_EQ(current_text(), "");
    window_->commands().execute("redo");
    EXPECT_EQ(current_text(), "ab");
}

TEST_F(MainWindowTest, CursorCommandsMoveTheCaret) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "ab\ncd").string())));
    const auto caret = [&] { return window_->current_document()->selections().primary(); };

    window_->commands().execute("cursorRight");
    EXPECT_EQ(caret(), (core::Selection{1, 1}));
    window_->commands().execute("cursorLeft");
    EXPECT_EQ(caret(), (core::Selection{0, 0}));
    window_->commands().execute("cursorDown");
    EXPECT_EQ(caret(), (core::Selection{3, 3}));
    window_->commands().execute("cursorUp");
    EXPECT_EQ(caret(), (core::Selection{0, 0}));
    window_->commands().execute("cursorEnd");
    EXPECT_EQ(caret(), (core::Selection{2, 2}));
    window_->commands().execute("cursorHome");
    EXPECT_EQ(caret(), (core::Selection{0, 0}));
}

TEST_F(MainWindowTest, DeleteCommandsRemoveTheCharacterBesideTheCaret) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc").string())));
    window_->commands().execute("cursorRight");
    window_->commands().execute("deleteLeft");
    EXPECT_EQ(current_text(), "bc");
    window_->commands().execute("deleteRight");
    EXPECT_EQ(current_text(), "c");
}

TEST_F(MainWindowTest, SelectAllAndTheClipboardCommandsEditTheText) {
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc").string())));
    window_->commands().execute("editor.action.selectAll");
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{0, 3}));

    window_->commands().execute("editor.action.clipboardCopyAction");
    EXPECT_EQ(QGuiApplication::clipboard()->text(), "abc");
    EXPECT_EQ(current_text(), "abc");

    window_->commands().execute("editor.action.clipboardCutAction");
    EXPECT_EQ(current_text(), "");
    window_->commands().execute("editor.action.clipboardPasteAction");
    window_->commands().execute("editor.action.clipboardPasteAction");
    EXPECT_EQ(current_text(), "abcabc");
}

TEST_F(MainWindowTest, FindCommandsOpenTheFindBarAndStepThroughMatches) {
    create_window();
    EXPECT_TRUE(window_->find_bar()->isHidden());
    window_->commands().execute("actions.find");
    EXPECT_FALSE(window_->find_bar()->isHidden());
    EXPECT_FALSE(window_->find_bar()->replace_field()->isVisibleTo(window_->find_bar()));
    window_->commands().execute("editor.action.startFindReplaceAction");
    EXPECT_TRUE(window_->find_bar()->replace_field()->isVisibleTo(window_->find_bar()));

    type("a b a b");
    window_->find_bar()->find_field()->clear();
    window_->find_bar()->find_field()->setText("b");
    ASSERT_EQ(window_->current_document()->selections().primary(), (core::Selection{2, 3}));
    window_->commands().execute("editor.action.nextMatchFindAction");
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{6, 7}));
    window_->commands().execute("editor.action.previousMatchFindAction");
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{2, 3}));
}

TEST_F(MainWindowTest, SaveAndCloseCommandsActOnTheShownDocument) {
    create_window();
    const auto path = write("a.txt", "abc");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("X");
    window_->commands().execute("workbench.action.files.save");
    EXPECT_EQ(*platform::read_file(path), "Xabc");
    EXPECT_FALSE(window_->isWindowModified());

    ASSERT_EQ(window_->open_document_count(), 2U);
    window_->commands().execute("workbench.action.closeActiveEditor");
    EXPECT_EQ(window_->open_document_count(), 1U);
}

TEST_F(MainWindowTest, TheMenusRunTheirCommands) {
    create_window();
    window_->commands().execute("workbench.action.splitEditorRight");
    window_->commands().execute("workbench.action.focusPreviousGroup");
    // Save All needs a document with unsaved changes, and Revert File one with a file.
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    type("x");
    const std::vector<std::string> command_ids = {
        "workbench.action.files.newUntitledFile",
        "workbench.action.files.openFile",
        "workbench.action.quickOpen",
        "workbench.action.files.save",
        "workbench.action.files.saveAs",
        "saveAll",
        "workbench.action.files.revert",
        "workbench.action.toggleAutoSave",
        "workbench.action.editorLayoutSingle",
        "workbench.actions.view.problems",
        "workbench.action.editorLayoutTwoColumns",
        "workbench.action.editorLayoutThreeColumns",
        "workbench.action.editorLayoutTwoRows",
        "workbench.action.editorLayoutThreeRows",
        "workbench.action.editorLayoutTwoByTwoGrid",
        "workbench.action.editorLayoutTwoRowsRight",
        "workbench.action.editorLayoutTwoColumnsBottom",
        "workbench.action.toggleEditorGroupLayout",
        "workbench.action.nextEditor",
        "workbench.action.previousEditor",
        "workbench.action.nextEditorInGroup",
        "workbench.action.previousEditorInGroup",
        "workbench.action.openNextRecentlyUsedEditor",
        "workbench.action.openPreviousRecentlyUsedEditor",
        "workbench.action.openNextRecentlyUsedEditorInGroup",
        "workbench.action.openPreviousRecentlyUsedEditorInGroup",
        "workbench.action.focusFirstEditorGroup",
        "workbench.action.focusSecondEditorGroup",
        "workbench.action.focusThirdEditorGroup",
        "workbench.action.focusFourthEditorGroup",
        "workbench.action.focusFifthEditorGroup",
        "workbench.action.focusLeftGroup",
        "workbench.action.focusRightGroup",
        "workbench.action.focusAboveGroup",
        "workbench.action.focusBelowGroup",
        "editor.action.insertCursorAbove",
        "editor.action.insertCursorBelow",
        "editor.action.insertCursorAtEndOfEachLineSelected",
        "editor.action.addSelectionToPreviousFindMatch",
        "editor.action.copyLinesUpAction",
        "editor.action.copyLinesDownAction",
        "editor.action.moveLinesUpAction",
        "editor.action.moveLinesDownAction",
        "editor.action.duplicateSelection",
        "workbench.action.toggleMultiCursorModifier",
        "editor.action.toggleColumnSelection",
        "editor.action.renderWhitespace.none",
        "editor.action.renderWhitespace.boundary",
        "editor.action.renderWhitespace.selection",
        "editor.action.renderWhitespace.trailing",
        "editor.action.renderWhitespace.all",
        "editor.action.toggleRenderControlCharacter",
        "editor.action.toggleWordWrap",
        "workbench.view.explorer",
        "workbench.action.closeActiveEditor",
        "workbench.action.closeWindow",
        "workbench.action.quit",
        "workbench.action.toggleFullScreen",
        "workbench.action.toggleZenMode",
        "workbench.action.toggleCenteredLayout",
        "editor.action.commentLine",
        "editor.action.blockComment",
        "workbench.action.openDocumentationUrl",
        "workbench.action.openIssueReporter",
        "workbench.action.openLicenseUrl",
        "workbench.action.showAboutDialog",
        "workbench.action.keybindingsReference",
        "workbench.action.zoomIn",
        "workbench.action.zoomOut",
        "workbench.action.zoomReset",
        "workbench.action.showMultipleEditorTabs",
        "workbench.action.showEditorTab",
        "workbench.action.hideEditorTabs",
        "undo",
        "redo",
        "editor.action.clipboardCutAction",
        "editor.action.clipboardCopyAction",
        "editor.action.clipboardPasteAction",
        "editor.action.selectAll",
        "actions.find",
        "editor.action.startFindReplaceAction",
        "workbench.action.togglePanel",
        "workbench.action.toggleSidebarVisibility",
        "workbench.action.toggleStatusbarVisibility",
        "workbench.action.toggleSidebarPosition",
        "workbench.action.gotoLine",
        "editor.action.revealDefinition",
        "workbench.action.gotoSymbol",
        "editor.action.jumpToBracket",
        "editor.action.smartSelect.expand",
        "editor.action.smartSelect.shrink",
        "workbench.action.openSettings",
        "workbench.action.openGlobalKeybindings",
        "workbench.action.selectTheme",
        "workbench.action.newWindow",
        "workbench.action.activityBarLocation.default",
        "workbench.action.activityBarLocation.hide",
        "workbench.action.positionPanelTop",
        "workbench.action.positionPanelLeft",
        "workbench.action.positionPanelRight",
        "workbench.action.positionPanelBottom",
        "workbench.action.splitEditorRight",
        "workbench.action.splitEditorDown",
        "workbench.action.splitEditorLeft",
        "workbench.action.splitEditorUp",
        "workbench.action.focusNextGroup",
        "workbench.action.focusPreviousGroup",
        "workbench.action.showCommands",
    };
    std::vector<std::string> executed;
    const auto commands = window_->commands().commands();
    for (const auto& command : commands) {
        window_->commands().add(
            command.id, command.title,
            [&executed, id = command.id](const json&) { executed.push_back(id); });
    }

    for (const std::string& id : command_ids) {
        QAction* found = menu_action(id);
        ASSERT_NE(found, nullptr) << id;
        EXPECT_TRUE(found->isEnabled()) << id;
        executed.clear();
        found->trigger();
        EXPECT_EQ(executed, std::vector<std::string>{id}) << id;
    }
}

TEST_F(MainWindowTest, TheSplitCommandsSplitTheFocusedGroupInEveryDirection) {
    struct Case {
        const char* id;
        workbench::Orientation orientation;
        bool new_group_first;
    };
    const std::vector<Case> cases = {
        {"workbench.action.splitEditorRight", workbench::Orientation::horizontal, false},
        {"workbench.action.splitEditorDown", workbench::Orientation::vertical, false},
        {"workbench.action.splitEditorLeft", workbench::Orientation::horizontal, true},
        {"workbench.action.splitEditorUp", workbench::Orientation::vertical, true},
    };
    for (const Case& c : cases) {
        create_window();
        const workbench::GroupId original = window_->editor_layout().group_ids().front();
        window_->commands().execute(c.id);
        const auto ids = window_->editor_layout().group_ids();
        ASSERT_EQ(ids.size(), 2u) << c.id;
        EXPECT_EQ(window_->editor_layout().root().orientation, c.orientation) << c.id;
        EXPECT_EQ(ids[c.new_group_first ? 1 : 0], original) << c.id;
    }
}

TEST_F(MainWindowTest, NewUntitledFileOpensAnotherUntitledDocument) {
    create_window();
    const std::size_t before = window_->open_document_count();
    window_->commands().execute("workbench.action.files.newUntitledFile");
    EXPECT_EQ(window_->open_document_count(), before + 1);
    EXPECT_TRUE(window_->current_document()->text().empty());
}

TEST_F(MainWindowTest, CloseWindowClosesTheWindow) {
    create_window();
    window_->show();
    ASSERT_TRUE(window_->isVisible());
    window_->commands().execute("workbench.action.closeWindow");
    EXPECT_FALSE(window_->isVisible());
}

TEST_F(MainWindowTest, ToggleFullScreenEntersAndLeavesFullscreenAndKeepsAMaximizedWindow) {
    create_window();
    window_->showMaximized();
    QApplication::processEvents();
    ASSERT_TRUE(window_->isMaximized());

    window_->commands().execute("workbench.action.toggleFullScreen");
    QApplication::processEvents();
    EXPECT_TRUE(window_->isFullScreen());
    window_->commands().execute("workbench.action.toggleFullScreen");
    QApplication::processEvents();
    EXPECT_FALSE(window_->isFullScreen());
    EXPECT_TRUE(window_->isMaximized());
}

// --- title bar ---

class MainWindowTitleBarTest : public MainWindowTest {
protected:
    void SetUp() override {
        MainWindowTest::SetUp();
        custom_title_bar_ = true;
    }
    void TearDown() override {
        qunsetenv("ANVIL_NATIVE_FRAME");
        MainWindowTest::TearDown();
    }

    // A mouse move over the editor, at the position in the window.
    void move_pointer(QPoint in_window) {
        QWidget* target = window_->view();
        QMouseEvent event(QEvent::MouseMove, target->mapFrom(window_.get(), in_window),
                          window_->mapToGlobal(in_window), Qt::NoButton, Qt::NoButton,
                          Qt::NoModifier);
        QApplication::sendEvent(target, &event);
    }
};

TEST_F(MainWindowTitleBarTest, TheWindowHasNoFrameAndTheTitleBarIsItsTopRow) {
    create_window();
    ASSERT_TRUE(window_->has_custom_title_bar());
    EXPECT_TRUE(window_->windowFlags().testFlag(Qt::FramelessWindowHint));
    ASSERT_NE(window_->title_bar(), nullptr);
    EXPECT_TRUE(window_->workbench()->isAncestorOf(window_->title_bar()));
    EXPECT_TRUE(window_->workbench()->is_visible(Part::title_bar));
    EXPECT_EQ(window_->title_bar()->mapTo(window_.get(), QPoint(0, 0)), QPoint(0, 0));
    EXPECT_EQ(window_->title_bar()->width(), window_->width());
    EXPECT_EQ(window_->title_bar()->height(), 35);
}

TEST_F(MainWindowTitleBarTest, TheMenuBarIsInTheTitleBarAndItsMenusWork) {
    create_window();
    ASSERT_TRUE(window_->has_custom_title_bar());
    EXPECT_EQ(window_->menu_bar()->parentWidget(), window_->title_bar());
    EXPECT_EQ(window_->menu_bar()->actions().size(), 8);

    int saved = 0;
    window_->commands().add("workbench.action.files.save", "Save",
                            [&saved](const json&) { ++saved; });
    QAction* save = menu_action("workbench.action.files.save");
    ASSERT_NE(save, nullptr);
    save->trigger();
    EXPECT_EQ(saved, 1);
}

TEST_F(MainWindowTitleBarTest, WithoutTheOptionTheWindowHasTheSystemsFrame) {
    custom_title_bar_ = false;
    create_window();
    EXPECT_FALSE(window_->has_custom_title_bar());
    EXPECT_FALSE(window_->windowFlags().testFlag(Qt::FramelessWindowHint));
    EXPECT_EQ(window_->title_bar(), nullptr);
    EXPECT_FALSE(window_->workbench()->is_visible(Part::title_bar));
    EXPECT_EQ(window_->menu_bar()->parentWidget(), window_.get());
}

TEST_F(MainWindowTitleBarTest, TheEnvironmentCanKeepTheSystemsFrame) {
    qputenv("ANVIL_NATIVE_FRAME", "1");
    create_window();
    EXPECT_FALSE(window_->has_custom_title_bar());
    EXPECT_FALSE(window_->windowFlags().testFlag(Qt::FramelessWindowHint));
}

TEST_F(MainWindowTitleBarTest, TheTitleBarStyleSettingChoosesTheFrame) {
    settings_file_ = write("settings.json", R"j({"window.titleBarStyle": "native"})j");
    create_window();
    EXPECT_FALSE(window_->has_custom_title_bar());
    EXPECT_FALSE(window_->windowFlags().testFlag(Qt::FramelessWindowHint));
    EXPECT_EQ(window_->menu_bar()->parentWidget(), window_.get());

    settings_file_ = write("settings.json", R"j({"window.titleBarStyle": "custom"})j");
    create_window();
    EXPECT_TRUE(window_->has_custom_title_bar());
    EXPECT_EQ(window_->menu_bar()->parentWidget(), window_->title_bar());
}

TEST_F(MainWindowTitleBarTest, ChangingTheStyleAppliesAfterARestart) {
    settings_file_ = write("settings.json", R"j({"window.titleBarStyle": "custom"})j");
    create_window();
    ASSERT_TRUE(window_->has_custom_title_bar());

    write("settings.json", R"j({"window.titleBarStyle": "native"})j");
    ASSERT_TRUE(wait_until([&] {
        return window_->settings().editor().title_bar_style == core::TitleBarStyle::native;
    }));
    QApplication::processEvents();
    EXPECT_TRUE(window_->has_custom_title_bar());

    create_window();
    EXPECT_FALSE(window_->has_custom_title_bar());
}

TEST_F(MainWindowTitleBarTest, ASettingThatIsNotAStyleLeavesTheCustomTitleBar) {
    settings_file_ = write("settings.json", R"j({"window.titleBarStyle": "inherit"})j");
    create_window();
    EXPECT_TRUE(window_->has_custom_title_bar());
    EXPECT_TRUE(window_->status_bar().message().contains("window.titleBarStyle"));
}

TEST_F(MainWindowTitleBarTest, TheCommandCenterAndTheLayoutControlsAreShownByDefault) {
    create_window();
    ASSERT_TRUE(window_->has_custom_title_bar());
    EXPECT_TRUE(window_->title_bar()->command_center_visible());
    EXPECT_TRUE(window_->title_bar()->command_center()->isVisible());
    EXPECT_EQ(window_->title_bar()->command_center()->text(), "Anvil");
    EXPECT_TRUE(window_->title_bar()->layout_controls_visible());
    EXPECT_TRUE(window_->title_bar()->sidebar_button()->isVisible());
    EXPECT_TRUE(window_->title_bar()->panel_button()->isVisible());
}

TEST_F(MainWindowTitleBarTest, ClickingTheCommandCenterOpensTheCommandPalette) {
    create_window();
    ASSERT_TRUE(window_->command_palette()->isHidden());
    window_->title_bar()->command_center()->click();
    EXPECT_TRUE(window_->command_palette()->isVisible());
}

TEST_F(MainWindowTitleBarTest, TheLayoutButtonsToggleThePartsAndFollowThemWhateverChangedThem) {
    create_window();
    ui::TitleBar* bar = window_->title_bar();
    ASSERT_NE(bar, nullptr);
    EXPECT_FALSE(window_->workbench()->is_visible(Part::sidebar));
    EXPECT_FALSE(bar->sidebar_button()->isChecked());
    EXPECT_FALSE(bar->panel_button()->isChecked());

    bar->sidebar_button()->click();
    EXPECT_TRUE(window_->workbench()->is_visible(Part::sidebar));
    EXPECT_TRUE(bar->sidebar_button()->isChecked());
    EXPECT_FALSE(bar->panel_button()->isChecked());

    bar->panel_button()->click();
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));
    EXPECT_TRUE(bar->panel_button()->isChecked());

    window_->commands().execute("workbench.action.toggleSidebarVisibility");
    EXPECT_FALSE(bar->sidebar_button()->isChecked());
    window_->commands().execute("workbench.action.togglePanel");
    EXPECT_FALSE(bar->panel_button()->isChecked());

    window_->workbench()->set_visible(Part::sidebar, true);
    EXPECT_TRUE(bar->sidebar_button()->isChecked());
    bar->sidebar_button()->click();
    EXPECT_FALSE(window_->workbench()->is_visible(Part::sidebar));
    EXPECT_FALSE(bar->sidebar_button()->isChecked());
}

TEST_F(MainWindowTitleBarTest, TheButtonsAndTheCommandCenterNameTheirKeys) {
    keybindings_file_ = scratch_ / "keybindings.json";
    create_window();
    ui::TitleBar* bar = window_->title_bar();
    EXPECT_EQ(bar->sidebar_button()->toolTip(), "Toggle Primary Side Bar (Ctrl+B)");
    EXPECT_EQ(bar->panel_button()->toolTip(), "Toggle Panel (Ctrl+J)");
    EXPECT_EQ(bar->command_center()->toolTip(), "Show All Commands (Ctrl+Shift+P)");

    write("keybindings.json",
          R"j([{"key": "ctrl+alt+b", "command": "workbench.action.toggleSidebarVisibility"}])j");
    ASSERT_TRUE(wait_until([&] {
        return bar->sidebar_button()->toolTip() == "Toggle Primary Side Bar (Ctrl+Alt+B)";
    }));
    EXPECT_EQ(bar->panel_button()->toolTip(), "Toggle Panel (Ctrl+J)");
}

TEST_F(MainWindowTitleBarTest, TheSettingsTurnTheCommandCenterAndTheLayoutControlsOff) {
    settings_file_ = write("settings.json",
                           R"j({"window.commandCenter": false,
                                "workbench.layoutControl.enabled": false})j");
    create_window();
    ui::TitleBar* bar = window_->title_bar();
    ASSERT_NE(bar, nullptr);
    EXPECT_FALSE(bar->command_center_visible());
    EXPECT_FALSE(bar->command_center()->isVisible());
    EXPECT_FALSE(bar->layout_controls_visible());
    EXPECT_FALSE(bar->sidebar_button()->isVisible());
    EXPECT_FALSE(bar->panel_button()->isVisible());
}

TEST_F(MainWindowTitleBarTest,
       EachSettingTurnsOffItsOwnPartAndTheyFollowChangesWhileTheWindowRuns) {
    settings_file_ = write("settings.json", R"j({"window.commandCenter": false})j");
    create_window();
    ui::TitleBar* bar = window_->title_bar();
    EXPECT_FALSE(bar->command_center()->isVisible());
    EXPECT_TRUE(bar->sidebar_button()->isVisible());

    write("settings.json", R"j({"workbench.layoutControl.enabled": false})j");
    ASSERT_TRUE(wait_until([&] { return !bar->sidebar_button()->isVisible(); }));
    EXPECT_TRUE(bar->command_center()->isVisible());
    EXPECT_FALSE(bar->panel_button()->isVisible());

    write("settings.json", "{}");
    ASSERT_TRUE(wait_until([&] { return bar->sidebar_button()->isVisible(); }));
    EXPECT_TRUE(bar->command_center()->isVisible());
}

TEST_F(MainWindowTitleBarTest, WithoutTheCommandCenterTheBarShowsTheWindowTitleAgain) {
    settings_file_ = write("settings.json", R"j({"window.commandCenter": false})j");
    create_window();
    ui::TitleBar* bar = window_->title_bar();
    const QImage untitled = bar->grab().toImage();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc").string())));
    EXPECT_NE(bar->grab().toImage(), untitled);
}

TEST_F(MainWindowTitleBarTest, TheTitleFollowsTheShownDocumentAndItsChanges) {
    create_window();
    ASSERT_TRUE(window_->has_custom_title_bar());
    EXPECT_EQ(window_->title_bar()->title(), "Untitled-1 — Anvil");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc").string())));
    EXPECT_EQ(window_->title_bar()->title(), "a.txt — Anvil");
    type("X");
    EXPECT_EQ(window_->title_bar()->title(), "a.txt — Anvil*");
}

TEST_F(MainWindowTitleBarTest, TheTitleBarShowsWhetherTheWindowIsActive) {
    create_window();
    const QPoint at(window_->width() / 2, 4);
    const auto background = [&] { return window_->title_bar()->grab().toImage().pixelColor(at); };
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    const QColor active = background();
    EXPECT_EQ(active, window_->colors().color("titleBar.activeBackground"));

    QWidget other;
    other.show();
    other.activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(&other));
    QApplication::processEvents();
    EXPECT_EQ(background(), window_->colors().color("titleBar.inactiveBackground"));
}

TEST_F(MainWindowTitleBarTest, TheMaximizeButtonMaximizesAndRestoresTheWindow) {
    create_window();
    auto* border = window_->findChild<ui::FrameBorder*>();
    ASSERT_NE(border, nullptr);
    EXPECT_TRUE(border->isVisible());

    window_->title_bar()->maximize_button()->click();
    QApplication::processEvents();
    EXPECT_TRUE(window_->isMaximized());
    EXPECT_EQ(window_->title_bar()->maximize_button()->accessibleName(), "Restore");
    EXPECT_FALSE(border->isVisible());

    window_->title_bar()->maximize_button()->click();
    QApplication::processEvents();
    EXPECT_FALSE(window_->isMaximized());
    EXPECT_EQ(window_->title_bar()->maximize_button()->accessibleName(), "Maximize");
    EXPECT_TRUE(border->isVisible());
}

TEST_F(MainWindowTitleBarTest, ADoubleClickOnTheTitleMaximizesTheWindow) {
    create_window();
    QMouseEvent double_click(QEvent::MouseButtonDblClick, QPointF(window_->width() / 2, 4),
                             window_->title_bar()->mapToGlobal(QPointF(window_->width() / 2, 4)),
                             Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(window_->title_bar(), &double_click);
    QApplication::processEvents();
    EXPECT_TRUE(window_->isMaximized());
}

TEST_F(MainWindowTitleBarTest, TheCloseButtonClosesTheWindow) {
    create_window();
    ASSERT_TRUE(window_->isVisible());
    window_->title_bar()->close_button()->click();
    EXPECT_FALSE(window_->isVisible());
}

TEST_F(MainWindowTitleBarTest, TheMinimizeButtonMinimizesTheWindow) {
    create_window();
    window_->title_bar()->minimize_button()->click();
    QApplication::processEvents();
    EXPECT_TRUE(window_->isMinimized());
}

TEST_F(MainWindowTitleBarTest, FullscreenHidesTheTitleBarUntilThePointerReachesTheTopEdge) {
    create_window();
    window_->showFullScreen();
    QApplication::processEvents();
    ASSERT_TRUE(window_->isFullScreen());
    EXPECT_FALSE(window_->workbench()->is_visible(Part::title_bar));

    move_pointer(QPoint(200, 300));
    EXPECT_FALSE(window_->workbench()->is_visible(Part::title_bar));
    move_pointer(QPoint(200, 0));
    EXPECT_TRUE(window_->workbench()->is_visible(Part::title_bar));
    move_pointer(QPoint(200, 20));
    EXPECT_TRUE(window_->workbench()->is_visible(Part::title_bar));
    move_pointer(QPoint(200, 300));
    EXPECT_FALSE(window_->workbench()->is_visible(Part::title_bar));

    window_->showNormal();
    QApplication::processEvents();
    EXPECT_TRUE(window_->workbench()->is_visible(Part::title_bar));
}

// The menu bar in the title bar is used with the keyboard and the pointer as VS Code's is.
class MainWindowMenuBarTest : public MainWindowTitleBarTest {
protected:
    void create_active_window() {
        create_window();
        ASSERT_TRUE(window_->has_custom_title_bar());
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        QApplication::processEvents();
    }
    QMenu* menu(int index) const {
        return window_->menu_bar()->actions().at(index)->menu();
    }
    QWidget* popup() const {
        return QApplication::activePopupWidget();
    }
    // Opens a menu as the user does with Alt and its mnemonic.
    void open_with_mnemonic(Qt::Key key) {
        QTest::keyClick(window_.get(), key, Qt::AltModifier);
        QApplication::processEvents();
    }
};

TEST_F(MainWindowMenuBarTest, AltAndAMnemonicOpenAMenuAndEscapeClosesIt) {
    create_active_window();
    EXPECT_EQ(popup(), nullptr);
    open_with_mnemonic(Qt::Key_F);
    EXPECT_EQ(popup(), menu(0));
    QTest::keyClick(popup(), Qt::Key_Escape);
    QApplication::processEvents();
    EXPECT_EQ(popup(), nullptr);

    open_with_mnemonic(Qt::Key_E);
    EXPECT_EQ(popup(), menu(1));
    QTest::keyClick(popup(), Qt::Key_Escape);
    open_with_mnemonic(Qt::Key_H);
    EXPECT_EQ(popup(), menu(7));
    QTest::keyClick(popup(), Qt::Key_Escape);
}

TEST_F(MainWindowMenuBarTest, TheArrowKeysMoveBetweenTheMenusAndTheirItems) {
    create_active_window();
    open_with_mnemonic(Qt::Key_F);
    ASSERT_EQ(popup(), menu(0));

    QTest::keyClick(popup(), Qt::Key_Right);
    QApplication::processEvents();
    EXPECT_EQ(popup(), menu(1));
    QTest::keyClick(popup(), Qt::Key_Right);
    QApplication::processEvents();
    EXPECT_EQ(popup(), menu(2));
    QTest::keyClick(popup(), Qt::Key_Left);
    QApplication::processEvents();
    EXPECT_EQ(popup(), menu(1));

    // Arriving by key chooses the first item.
    const QAction* first = menu(1)->activeAction();
    ASSERT_NE(first, nullptr);
    QTest::keyClick(popup(), Qt::Key_Down);
    EXPECT_NE(menu(1)->activeAction(), first);
    QTest::keyClick(popup(), Qt::Key_Up);
    EXPECT_EQ(menu(1)->activeAction(), first);
    QTest::keyClick(popup(), Qt::Key_Escape);
}

TEST_F(MainWindowMenuBarTest, AltAloneFocusesTheFirstMenuAndEscapeLeavesTheBar) {
    create_active_window();
    QTest::keyClick(window_.get(), Qt::Key_Alt);
    QApplication::processEvents();
    EXPECT_EQ(window_->menu_bar()->activeAction(), window_->menu_bar()->actions().at(0));
    QTest::keyClick(window_->menu_bar(), Qt::Key_Right);
    EXPECT_EQ(window_->menu_bar()->activeAction(), window_->menu_bar()->actions().at(1));
    QTest::keyClick(window_->menu_bar(), Qt::Key_Escape);
    QApplication::processEvents();
    EXPECT_EQ(window_->menu_bar()->activeAction(), nullptr);
}

TEST_F(MainWindowMenuBarTest, WhileAMenuIsOpenThePointerOpensTheMenuItIsOver) {
    create_active_window();
    open_with_mnemonic(Qt::Key_F);
    ASSERT_EQ(popup(), menu(0));

    QAction* edit = window_->menu_bar()->actions().at(1);
    const QPoint over_edit =
        window_->menu_bar()->mapToGlobal(window_->menu_bar()->actionGeometry(edit).center());
    QMouseEvent move(QEvent::MouseMove, menu(0)->mapFromGlobal(over_edit), over_edit, Qt::NoButton,
                     Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(popup(), &move);
    QApplication::processEvents();
    EXPECT_EQ(popup(), menu(1));
    QTest::keyClick(popup(), Qt::Key_Escape);
}

TEST_F(MainWindowMenuBarTest, TheMenusFollowTheMenuColorsOfTheTheme) {
    create_active_window();
    window_->colors().set_colors({{"menu.background", QColor("#202020")},
                                  {"menu.foreground", QColor("#dddddd")},
                                  {"menu.border", QColor("#404040")},
                                  {"menu.selectionBackground", QColor("#0078d4")},
                                  {"menu.selectionForeground", QColor("#ffffff")},
                                  {"menu.separatorBackground", QColor("#ff00ff")}});
    open_with_mnemonic(Qt::Key_F);
    ASSERT_EQ(popup(), menu(0));

    const auto first_separator = [&]() -> QAction* {
        for (QAction* action : menu(0)->actions()) {
            if (action->isSeparator()) {
                return action;
            }
        }
        return nullptr;
    };
    QImage image = menu(0)->grab().toImage();
    EXPECT_EQ(image.pixelColor(image.width() / 2, 3), QColor("#202020"));
    EXPECT_EQ(image.pixelColor(0, image.height() / 2), QColor("#404040"));
    QAction* separator = first_separator();
    ASSERT_NE(separator, nullptr);
    EXPECT_EQ(image.pixelColor(image.width() / 2, menu(0)->actionGeometry(separator).center().y()),
              QColor("#ff00ff"));

    QTest::keyClick(popup(), Qt::Key_Down);
    ASSERT_NE(menu(0)->activeAction(), nullptr);
    image = menu(0)->grab().toImage();
    const QRect chosen = menu(0)->actionGeometry(menu(0)->activeAction());
    EXPECT_EQ(image.pixelColor(chosen.right() - 4, chosen.center().y()), QColor("#0078d4"));
    QTest::keyClick(popup(), Qt::Key_Escape);
    QApplication::processEvents();

    window_->colors().set_colors({{"menu.background", QColor("#ff0000")}});
    open_with_mnemonic(Qt::Key_F);
    image = menu(0)->grab().toImage();
    EXPECT_EQ(image.pixelColor(image.width() / 2, 3), QColor("#ff0000"));
    QTest::keyClick(popup(), Qt::Key_Escape);
}

TEST_F(MainWindowMenuBarTest, ADisabledItemIsDimmerThanAnEnabledOne) {
    create_active_window();
    window_->colors().set_colors(
        {{"menu.background", QColor("#202020")}, {"menu.foreground", QColor("#dddddd")}});
    open_with_mnemonic(Qt::Key_F);
    const QImage image = menu(0)->grab().toImage();
    const auto brightest = [&](const std::string& command) {
        QAction* action = nullptr;
        for (QAction* candidate : menu(0)->actions()) {
            if (candidate->data().toString().toStdString() == command) {
                action = candidate;
            }
        }
        EXPECT_NE(action, nullptr) << command;
        int best = 0;
        const QRect row = menu(0)->actionGeometry(action);
        for (int y = row.top(); y <= row.bottom(); ++y) {
            for (int x = row.left(); x < row.left() + row.width() / 2; ++x) {
                best = std::max(best, image.pixelColor(x, y).lightness());
            }
        }
        return best;
    };
    // Open File exists and Open Workspace from File does not.
    const int enabled = brightest("workbench.action.files.openFile");
    const int disabled = brightest("workbench.action.openWorkspace");
    EXPECT_GT(enabled, 180);
    EXPECT_LT(disabled, enabled - 60);
    QTest::keyClick(popup(), Qt::Key_Escape);
}

// The action for `command` in the menu `index` as it is when the menu opens.
QAction* opened_action(QMenu* menu, const std::string& command) {
    emit menu->aboutToShow();
    std::vector<QMenu*> pending{menu};
    while (!pending.empty()) {
        QMenu* current = pending.back();
        pending.pop_back();
        for (QAction* action : current->actions()) {
            if (action->menu()) {
                pending.push_back(action->menu());
            } else if (action->data().toString().toStdString() == command) {
                return action;
            }
        }
    }
    return nullptr;
}

TEST_F(MainWindowMenuBarTest, AnItemWithAToggledConditionShowsTheSettingAsACheckMark) {
    settings_file_ = write("settings.json", R"j({"files.autoSave": "afterDelay"})j");
    create_window();
    QAction* auto_save = opened_action(menu(0), "workbench.action.toggleAutoSave");
    ASSERT_NE(auto_save, nullptr);
    EXPECT_TRUE(auto_save->isCheckable());
    EXPECT_TRUE(auto_save->isChecked());

    QAction* minimap = opened_action(menu(3), "editor.action.toggleMinimap");
    ASSERT_NE(minimap, nullptr);
    EXPECT_TRUE(minimap->isCheckable());
    EXPECT_TRUE(minimap->isChecked()) << "VS Code's default is on";

    window_->change_setting("editor.minimap.enabled", false);
    window_->change_setting("files.autoSave", "off");
    EXPECT_FALSE(opened_action(menu(3), "editor.action.toggleMinimap")->isChecked());
    EXPECT_FALSE(opened_action(menu(0), "workbench.action.toggleAutoSave")->isChecked());
}

TEST_F(MainWindowMenuBarTest, TheAutoSaveItemIsEnabledAndItsCheckMarkFollowsTheCommand) {
    settings_file_ = write("settings.json", "{}");
    create_window();
    QAction* item = opened_action(menu(0), "workbench.action.toggleAutoSave");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    EXPECT_FALSE(item->isChecked());
    item->trigger();
    EXPECT_TRUE(opened_action(menu(0), "workbench.action.toggleAutoSave")->isChecked());
}

TEST_F(MainWindowMenuBarTest, TheRenderWhitespaceCommandsSetTheSettingAndTheMenuChecksTheMode) {
    settings_file_ = write("settings.json", "{}");
    create_window();
    const std::vector<std::pair<std::string, core::RenderWhitespace>> modes = {
        {"none", core::RenderWhitespace::none},
        {"boundary", core::RenderWhitespace::boundary},
        {"selection", core::RenderWhitespace::selection},
        {"trailing", core::RenderWhitespace::trailing},
        {"all", core::RenderWhitespace::all}};
    for (const auto& [name, mode] : modes) {
        window_->commands().execute("editor.action.renderWhitespace." + name);
        EXPECT_EQ(window_->settings().editor().render_whitespace, mode) << name;
        EXPECT_NE(platform::read_file(settings_file_)->find("\"" + name + "\""), std::string::npos)
            << name;
        for (const auto& [other, unused] : modes) {
            QAction* item = opened_action(menu(3), "editor.action.renderWhitespace." + other);
            ASSERT_NE(item, nullptr) << other;
            EXPECT_TRUE(item->isEnabled()) << other;
            EXPECT_EQ(item->isChecked(), other == name) << "after " << name << ", item " << other;
        }
    }
}

namespace {

// The rows that the view shows its document in: its lines while nothing wraps.
std::size_t rows_of(const anvil::ui::EditorView* view) {
    return view->rows() ? view->rows()->row_count() : view->document()->text().line_count();
}

} // namespace

class MainWindowShowExplorerTest : public MainWindowMenuBarTest {
protected:
    void open_window(bool with_folder) {
        if (with_folder) {
            std::filesystem::create_directories(scratch_ / "folder");
            write("folder/a.txt", "a");
            workspace_ = *anvil::core::Workspace::open(scratch_ / "folder");
        }
        create_active_window();
    }
    void show() {
        window_->commands().execute("workbench.view.explorer");
        QApplication::processEvents();
    }
    // Null until the side bar has shown the Explorer.
    anvil::ui::ExplorerView* explorer() const {
        return qobject_cast<anvil::ui::ExplorerView*>(
            window_->sidebar()->container_widget("workbench.view.explorer"));
    }
    bool sidebar_visible() const {
        return window_->workbench()->is_visible(Part::sidebar);
    }
};

TEST_F(MainWindowShowExplorerTest, ShowsAndFocusesTheExplorerAndASecondUseGoesBackToTheEditor) {
    open_window(true);
    window_->workbench()->set_visible(Part::sidebar, false);
    ASSERT_FALSE(sidebar_visible());
    show();
    ASSERT_TRUE(sidebar_visible());
    ASSERT_NE(explorer(), nullptr);
    EXPECT_EQ(QApplication::focusWidget(), explorer()->tree());
    show();
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
    EXPECT_TRUE(sidebar_visible());
    // With the side bar shown and the editor focused, it takes the focus.
    show();
    EXPECT_EQ(QApplication::focusWidget(), explorer()->tree());
}

TEST_F(MainWindowShowExplorerTest, WithNoFolderTheOpenFolderButtonHasTheFocus) {
    open_window(false);
    show();
    ASSERT_NE(explorer(), nullptr);
    EXPECT_EQ(QApplication::focusWidget(), explorer()->open_folder_button());
    show();
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(MainWindowShowExplorerTest, TheMenuItemIsEnabledAndRunsIt) {
    open_window(true);
    QAction* item = opened_action(menu(3), "workbench.view.explorer");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    item->trigger();
    EXPECT_EQ(QApplication::focusWidget(), explorer()->tree());
}

TEST_F(MainWindowShowExplorerTest, ItsKeyRunsItFromTheEditorAndFromTheExplorer) {
    open_window(true);
    QTest::keyClick(window_->view(), Qt::Key_E, Qt::ControlModifier | Qt::ShiftModifier);
    ASSERT_NE(explorer(), nullptr);
    ASSERT_EQ(QApplication::focusWidget(), explorer()->tree());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_E,
                    Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

class MainWindowWordWrapTest : public MainWindowMenuBarTest {
protected:
    // A line far wider than any window of the tests.
    static std::string wide() {
        std::string line;
        for (int word = 0; word < 300; ++word) {
            line += "word ";
        }
        return line;
    }
    void open_wide(const std::string& settings = "{}", const char* name = "wide.txt") {
        settings_file_ = write("settings.json", settings);
        create_active_window();
        open(name);
    }
    void open(const char* name) {
        const auto path = scratch_ / name;
        if (!std::filesystem::exists(path)) {
            write(name, wide());
        }
        ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
        QApplication::processEvents();
    }
    bool wraps() const {
        return rows_of(window_->view()) > 1;
    }
    void toggle() {
        window_->commands().execute("editor.action.toggleWordWrap");
    }
    QAction* item() {
        return opened_action(menu(3), "editor.action.toggleWordWrap");
    }
    // Writes the settings file and waits for the window to have read it.
    void change_settings(const std::string& settings, anvil::core::WordWrap expected) {
        write("settings.json", settings);
        ASSERT_TRUE(wait_until([&] { return window_->settings().editor().word_wrap == expected; }));
    }
};

TEST_F(MainWindowWordWrapTest, TheSettingWrapsEveryEditorAndAChangeAppliesAtOnce) {
    open_wide();
    EXPECT_FALSE(wraps());
    change_settings(R"j({"editor.wordWrap": "on"})j", anvil::core::WordWrap::on);
    EXPECT_TRUE(wraps());
    EXPECT_EQ(window_->view()->wrapping(), anvil::ui::EditorView::Wrapping::view);

    change_settings(R"j({"editor.wordWrap": "wordWrapColumn", "editor.wordWrapColumn": 20})j",
                    anvil::core::WordWrap::word_wrap_column);
    EXPECT_EQ(window_->view()->rows()->options().column, 20U);
    write("settings.json",
          R"j({"editor.wordWrap": "wordWrapColumn", "editor.wordWrapColumn": 30})j");
    ASSERT_TRUE(wait_until([&] { return window_->view()->rows()->options().column == 30U; }));

    change_settings(R"j({"editor.wordWrap": "bounded", "editor.wordWrapColumn": 3000})j",
                    anvil::core::WordWrap::bounded);
    EXPECT_EQ(window_->view()->wrapping(), anvil::ui::EditorView::Wrapping::bounded);
    EXPECT_LT(window_->view()->rows()->options().column, 3000U);

    change_settings("{}", anvil::core::WordWrap::off);
    EXPECT_FALSE(wraps());
}

TEST_F(MainWindowWordWrapTest, AFileOpenedWithTheSettingOnIsWrapped) {
    open_wide(R"j({"editor.wordWrap": "on"})j");
    EXPECT_TRUE(wraps());
}

TEST_F(MainWindowWordWrapTest, TheCommandOverridesTheSettingForOneFileAndWritesNothing) {
    open_wide("{ }");
    open("other.txt");
    open("wide.txt");
    toggle();
    EXPECT_TRUE(wraps());
    EXPECT_EQ(*platform::read_file(settings_file_), "{ }");

    // The other file is not wrapped, and the first one still is when it is shown again.
    open("other.txt");
    EXPECT_FALSE(wraps());
    open("wide.txt");
    EXPECT_TRUE(wraps());

    // The next use removes the override.
    toggle();
    EXPECT_FALSE(wraps());
    change_settings(R"j({"editor.wordWrap": "on"})j", anvil::core::WordWrap::on);
    EXPECT_TRUE(wraps()) << "the setting rules again";
}

TEST_F(MainWindowWordWrapTest, TheOverrideTurnsWrappingOffAndOutlastsAChangeOfTheSetting) {
    open_wide(R"j({"editor.wordWrap": "on"})j");
    toggle();
    EXPECT_FALSE(wraps());
    change_settings(R"j({"editor.wordWrap": "bounded"})j", anvil::core::WordWrap::bounded);
    EXPECT_FALSE(wraps());
    toggle();
    EXPECT_EQ(window_->view()->wrapping(), anvil::ui::EditorView::Wrapping::bounded);
}

TEST_F(MainWindowWordWrapTest, AnOverrideOnWrapsAtTheWidthOfTheEditor) {
    open_wide(R"j({"editor.wordWrapColumn": 20})j");
    toggle();
    EXPECT_EQ(window_->view()->wrapping(), anvil::ui::EditorView::Wrapping::view);
    EXPECT_GT(window_->view()->rows()->options().column, 20U);
}

TEST_F(MainWindowWordWrapTest, EveryViewOfTheDocumentFollowsTheOverride) {
    open_wide();
    const auto first = window_->editor_layout().focused();
    ASSERT_TRUE(window_->editor_layout().split(first, anvil::workbench::Direction::right,
                                               anvil::workbench::SplitContent::copy_active));
    QApplication::processEvents();
    anvil::ui::EditorView* left = window_->editor_area()->group(first)->view();
    ASSERT_NE(left, window_->view());
    ASSERT_EQ(left->document(), window_->view()->document());
    toggle();
    EXPECT_GT(rows_of(left), 1U);
    EXPECT_GT(rows_of(window_->view()), 1U);
    toggle();
    EXPECT_EQ(rows_of(left), 1U);
}

TEST_F(MainWindowWordWrapTest, ClosingTheDocumentForgetsTheOverrideAndLetsTheDocumentGo) {
    open_wide();
    open("other.txt");
    open("wide.txt");
    const std::weak_ptr<anvil::core::Document> closed = window_->view()->document();
    toggle();
    window_->commands().execute("workbench.action.closeActiveEditor");
    QApplication::processEvents();
    EXPECT_TRUE(closed.expired());
    open("wide.txt");
    EXPECT_FALSE(wraps());
}

TEST_F(MainWindowWordWrapTest, TheMenuItemChecksAndRunsTheCommand) {
    open_wide();
    ASSERT_NE(item(), nullptr);
    EXPECT_TRUE(item()->isEnabled());
    EXPECT_FALSE(item()->isChecked());
    item()->trigger();
    EXPECT_TRUE(wraps());
    EXPECT_TRUE(item()->isChecked());
}

TEST_F(MainWindowWordWrapTest, ScreenshotOfAWrappedFileInTheWindow) {
    open_wide();
    write(
        "notes.md",
        "# Word wrap\n\nA paragraph of prose is one long line in the file, and with wrapping on it "
        "shows on as many rows as the width of the editor needs, breaking between words.\n\n"
        "- A list item that also goes on for longer than the editor is wide, so that its second "
        "row shows under the first, with the same indent as the line itself.\n"
        "    An indented line keeps its indent on every row that it takes, which makes it easy to "
        "see where the next line of the file begins.\n");
    open("notes.md");
    QApplication::processEvents();
    toggle();
    QApplication::processEvents();
    EXPECT_GT(rows_of(window_->view()), window_->view()->document()->text().line_count());
    EXPECT_EQ(window_->view()->horizontalScrollBar()->maximum(), 0);
    EXPECT_FALSE(window_->view()->horizontalScrollBar()->isVisible());
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/main_window_word_wrap.png");
    }
}

TEST_F(MainWindowWordWrapTest, AltZTogglesWrapping) {
    open_wide();
    QTest::keyClick(window_->view(), Qt::Key_Z, Qt::AltModifier);
    EXPECT_TRUE(wraps());
    QTest::keyClick(window_->view(), Qt::Key_Z, Qt::AltModifier);
    EXPECT_FALSE(wraps());
}

TEST_F(MainWindowMenuBarTest, TheControlCharacterCommandFlipsTheSettingAndTheMenuChecksIt) {
    settings_file_ = write("settings.json", "{}");
    create_window();
    EXPECT_TRUE(window_->settings().editor().render_control_characters);
    EXPECT_TRUE(opened_action(menu(3), "editor.action.toggleRenderControlCharacter")->isChecked());
    window_->commands().execute("editor.action.toggleRenderControlCharacter");
    EXPECT_FALSE(window_->settings().editor().render_control_characters);
    EXPECT_FALSE(opened_action(menu(3), "editor.action.toggleRenderControlCharacter")->isChecked());
    window_->commands().execute("editor.action.toggleRenderControlCharacter");
    EXPECT_TRUE(window_->settings().editor().render_control_characters);
}

TEST_F(MainWindowMenuBarTest, TheMultiCursorModifierItemOffersTheOtherModifierAndSwitchesIt) {
    settings_file_ = write("settings.json", "{}");
    create_window();
    QAction* item = opened_action(menu(2), "workbench.action.toggleMultiCursorModifier");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    EXPECT_TRUE(item->text().contains("Ctrl+Click")) << item->text().toStdString();
    EXPECT_EQ(window_->settings().editor().multi_cursor_modifier, core::MultiCursorModifier::alt);

    item->trigger();
    EXPECT_EQ(window_->settings().editor().multi_cursor_modifier,
              core::MultiCursorModifier::ctrl_cmd);
    EXPECT_NE(platform::read_file(settings_file_)->find("\"ctrlCmd\""), std::string::npos);
    item = opened_action(menu(2), "workbench.action.toggleMultiCursorModifier");
    EXPECT_TRUE(item->text().contains("Alt+Click")) << item->text().toStdString();

    item->trigger();
    EXPECT_EQ(window_->settings().editor().multi_cursor_modifier, core::MultiCursorModifier::alt);
}

TEST_F(MainWindowMenuBarTest, TheSwitchedModifierIsTheOneThatAddsACursor) {
    settings_file_ = write("settings.json", "{}");
    create_window();
    type("ab\ncd");
    const auto click_at = [&](std::size_t offset, Qt::KeyboardModifiers modifiers) {
        const QPoint point = window_->view()->cursor_rect(offset).center();
        for (const QEvent::Type type : {QEvent::MouseButtonPress, QEvent::MouseButtonRelease}) {
            QMouseEvent event(
                type, QPointF(point), window_->view()->viewport()->mapToGlobal(QPointF(point)),
                Qt::LeftButton, type == QEvent::MouseButtonRelease ? Qt::NoButton : Qt::LeftButton,
                modifiers);
            QApplication::sendEvent(window_->view()->viewport(), &event);
        }
    };
    const auto cursors = [&] { return window_->current_document()->selections().all().size(); };
    click_at(4, Qt::NoModifier);
    click_at(0, Qt::ControlModifier);
    EXPECT_EQ(cursors(), 1u) << "Ctrl+click is a plain click while Alt is the modifier";
    click_at(4, Qt::NoModifier);
    click_at(0, Qt::AltModifier);
    EXPECT_EQ(cursors(), 2u);

    window_->commands().execute("workbench.action.toggleMultiCursorModifier");
    click_at(4, Qt::NoModifier);
    click_at(0, Qt::AltModifier);
    EXPECT_EQ(cursors(), 1u);
    click_at(4, Qt::NoModifier);
    click_at(0, Qt::ControlModifier);
    EXPECT_EQ(cursors(), 2u);
}

TEST_F(MainWindowMenuBarTest, TheColumnSelectionItemIsCheckedWhileTheModeIsOn) {
    settings_file_ = write("settings.json", "{}");
    create_window();
    QAction* item = opened_action(menu(2), "editor.action.toggleColumnSelection");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    EXPECT_FALSE(item->isChecked());
    item->trigger();
    EXPECT_TRUE(window_->settings().editor().column_selection);
    EXPECT_TRUE(opened_action(menu(2), "editor.action.toggleColumnSelection")->isChecked());
    window_->commands().execute("editor.action.toggleColumnSelection");
    EXPECT_FALSE(window_->settings().editor().column_selection);
}

TEST_F(MainWindowMenuBarTest, SaveAllWaitsForUnsavedChangesAndRevertForAFile) {
    settings_file_ = write("settings.json", "{}");
    create_window();
    EXPECT_FALSE(opened_action(menu(0), "saveAll")->isEnabled()) << "nothing is unsaved";
    EXPECT_FALSE(opened_action(menu(0), "workbench.action.files.revert")->isEnabled())
        << "an untitled document has no file";
    window_->view()->setFocus();
    QKeyEvent press(QEvent::KeyPress, Qt::Key_X, Qt::NoModifier, "x");
    QApplication::sendEvent(window_->view(), &press);
    EXPECT_TRUE(opened_action(menu(0), "saveAll")->isEnabled());
    EXPECT_FALSE(opened_action(menu(0), "workbench.action.files.revert")->isEnabled());

    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    EXPECT_TRUE(opened_action(menu(0), "workbench.action.files.revert")->isEnabled());
}

TEST_F(MainWindowMenuBarTest, TheGoMenuSwitchesEditorsAndGroupsAndTheThirdGroupWaitsForGroups) {
    settings_file_ = write("settings.json", "{}");
    create_window();
    for (const char* id :
         {"workbench.action.nextEditor", "workbench.action.previousEditor",
          "workbench.action.openNextRecentlyUsedEditor",
          "workbench.action.openPreviousRecentlyUsedEditorInGroup",
          "workbench.action.focusFirstEditorGroup", "workbench.action.focusSecondEditorGroup"}) {
        QAction* item = opened_action(menu(4), id);
        ASSERT_NE(item, nullptr) << id;
        EXPECT_TRUE(item->isEnabled()) << id;
    }
    EXPECT_FALSE(opened_action(menu(4), "workbench.action.focusThirdEditorGroup")->isEnabled());
    EXPECT_FALSE(opened_action(menu(4), "workbench.action.focusLeftGroup")->isEnabled());
    window_->commands().execute("workbench.action.splitEditorRight");
    window_->commands().execute("workbench.action.splitEditorRight");
    for (const char* id : {"workbench.action.focusThirdEditorGroup",
                           "workbench.action.focusLeftGroup", "workbench.action.focusBelowGroup"}) {
        EXPECT_TRUE(opened_action(menu(4), id)->isEnabled()) << id;
    }
}

TEST_F(MainWindowMenuBarTest, TheEditorLayoutItemsOfTheViewMenuArrangeTheGroups) {
    settings_file_ = write("settings.json", "{}");
    create_window();
    QAction* two = opened_action(menu(3), "workbench.action.editorLayoutTwoColumns");
    ASSERT_NE(two, nullptr);
    EXPECT_TRUE(two->isEnabled());
    EXPECT_TRUE(opened_action(menu(3), "workbench.action.toggleEditorGroupLayout")->isEnabled());
    two->trigger();
    EXPECT_EQ(window_->editor_layout().group_ids().size(), 2u);
    opened_action(menu(3), "workbench.action.editorLayoutSingle")->trigger();
    EXPECT_EQ(window_->editor_layout().group_ids().size(), 1u);
}

TEST_F(MainWindowMenuBarTest, AnItemThatIsNotToggledIsNotCheckable) {
    create_window();
    QAction* open = opened_action(menu(0), "workbench.action.files.openFile");
    ASSERT_NE(open, nullptr);
    EXPECT_FALSE(open->isCheckable());
}

TEST_F(MainWindowMenuBarTest, TheCheckMarksOfThePartsThatTheWindowHasFollowThem) {
    create_window();
    for (const bool shown : {true, false, true}) {
        window_->workbench()->set_visible(Part::sidebar, shown);
        window_->workbench()->set_visible(Part::panel, shown);
        EXPECT_EQ(opened_action(menu(3), "workbench.action.toggleSidebarVisibility")->isChecked(),
                  shown);
        EXPECT_EQ(opened_action(menu(3), "workbench.action.togglePanel")->isChecked(), shown);
    }
}

TEST_F(MainWindowMenuBarTest,
       AnItemWhosePreconditionDoesNotHoldIsDisabledAndEnabledAgainWhenItDoes) {
    create_window();
    EXPECT_TRUE(opened_action(menu(0), "workbench.action.files.save")->isEnabled());
    EXPECT_TRUE(opened_action(menu(0), "workbench.action.files.saveAs")->isEnabled());

    window_->commands().execute("workbench.action.splitEditorRight");
    window_->commands().execute("workbench.action.closeActiveEditor");
    ASSERT_TRUE(window_->editor_layout().group(window_->editor_layout().focused())->tabs.empty());
    EXPECT_FALSE(opened_action(menu(0), "workbench.action.files.save")->isEnabled());
    EXPECT_FALSE(opened_action(menu(0), "workbench.action.files.saveAs")->isEnabled());
    EXPECT_FALSE(opened_action(menu(0), "workbench.action.closeActiveEditor")->isEnabled());

    window_->commands().execute("workbench.action.files.newUntitledFile");
    EXPECT_TRUE(opened_action(menu(0), "workbench.action.files.save")->isEnabled());
}

class MenuStyleTest : public MainWindowMenuBarTest {
protected:
    static constexpr const char* background = "#202020";

    // Opens the File menu with known colors; the first item is not the one that is chosen.
    void open_file_menu(const char* settings = "{}") {
        settings_file_ = write("settings.json", settings);
        create_active_window();
        window_->colors().set_colors(
            {{"menu.background", QColor(background)}, {"menu.foreground", QColor("#dddddd")}});
        open_with_mnemonic(Qt::Key_F);
        ASSERT_EQ(popup(), menu(0));
        menu(0)->setActiveAction(nullptr);
        image_ = menu(0)->grab().toImage();
    }
    QAction* action(const std::string& command) const {
        for (QAction* candidate : menu(0)->actions()) {
            if (candidate->data().toString().toStdString() == command) {
                return candidate;
            }
        }
        for (QAction* candidate : menu(0)->actions()) {
            if (candidate->menu() && candidate->text().contains(QString::fromStdString(command))) {
                return candidate;
            }
        }
        ADD_FAILURE() << "no item " << command;
        return nullptr;
    }
    // The columns in [from, to) of the item's row that differ from the background.
    std::vector<int> ink(QAction* item, int from, int to) const {
        const QRect row = menu(0)->actionGeometry(item);
        std::vector<int> columns;
        for (int x = from; x < to; ++x) {
            for (int y = row.top(); y <= row.bottom(); ++y) {
                if (image_.pixelColor(x, y) != QColor(background)) {
                    columns.push_back(x);
                    break;
                }
            }
        }
        return columns;
    }
    int rightmost_ink(QAction* item) const {
        const auto columns = ink(item, 1, image_.width() - 1);
        return columns.empty() ? -1 : columns.back();
    }

    QImage image_;
};

TEST_F(MenuStyleTest, ACheckedItemDrawsTheCheckInTheColumnAtTheLeft) {
    open_file_menu(R"j({"files.autoSave": "afterDelay"})j");
    QAction* checked = action("workbench.action.toggleAutoSave");
    QAction* unchecked = action("workbench.action.files.save");
    ASSERT_TRUE(checked->isChecked());
    const auto marks = ink(checked, 1, ui::MenuStyle::label_left - 4);
    EXPECT_GE(marks.size(), 6u) << "the check";
    EXPECT_TRUE(ink(unchecked, 1, ui::MenuStyle::label_left - 4).empty());
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image_.save(QString::fromUtf8(directory) + "/file_menu.png");
    }
}

TEST_F(MenuStyleTest, ASubmenuItemDrawsTheChevronAtTheRightEdge) {
    open_file_menu();
    QAction* submenu = action("Recent");
    QAction* plain = action("workbench.action.files.openFolder");
    const int from = image_.width() - ui::MenuStyle::chevron_center_from_right - 8;
    const auto chevron = ink(submenu, from, from + 16);
    EXPECT_GE(chevron.size(), 3u);
    EXPECT_TRUE(ink(plain, from, from + 16).empty());
}

TEST_F(MenuStyleTest, ShortcutsEndAtTheSameDistanceFromTheRightEdgeWhateverTheirWidth) {
    open_file_menu();
    const int expected = image_.width() - 1 - ui::MenuStyle::shortcut_right;
    QAction* short_one = action("workbench.action.files.openFile");
    QAction* long_one = action("workbench.action.files.saveAs");
    ASSERT_FALSE(menu(0)->actionGeometry(short_one).isEmpty());
    for (QAction* item : {short_one, long_one}) {
        EXPECT_NEAR(rightmost_ink(item), expected, 3) << item->text().toStdString();
    }
    EXPECT_NEAR(rightmost_ink(short_one), rightmost_ink(long_one), 2);
}

TEST_F(MenuStyleTest, TheItemsAndSeparatorsHaveVSCodesHeights) {
    open_file_menu();
    EXPECT_EQ(menu(0)->actionGeometry(action("workbench.action.files.openFile")).height(),
              ui::MenuStyle::item_height);
    for (QAction* item : menu(0)->actions()) {
        if (item->isSeparator()) {
            EXPECT_EQ(menu(0)->actionGeometry(item).height(), ui::MenuStyle::separator_height);
        }
    }
    const QRect open = menu(0)->actionGeometry(action("workbench.action.files.openFile"));
    const auto text = ink(action("workbench.action.files.openFile"), 1, 60);
    ASSERT_FALSE(text.empty());
    EXPECT_NEAR(text.front(), ui::MenuStyle::label_left, 3);
    EXPECT_GE(open.width(), 200);
}

TEST_F(MenuStyleTest, ASubmenuIsDrawnByTheStyleOfItsMenu) {
    open_file_menu();
    QMenu* recent = action("Recent")->menu();
    ASSERT_FALSE(recent->actions().isEmpty());
    recent->popup(menu(0)->mapToGlobal(menu(0)->actionGeometry(action("Recent")).topRight()));
    QApplication::processEvents();
    const QAction* first = recent->actions().first();
    EXPECT_EQ(recent->actionGeometry(const_cast<QAction*>(first)).height(),
              ui::MenuStyle::item_height);
    recent->close();
    QTest::keyClick(popup(), Qt::Key_Escape);
}

TEST_F(MenuStyleTest, AMenuTakesItsColorsFromTheThemeWhenItIsDrawn) {
    open_file_menu();
    EXPECT_EQ(image_.pixelColor(image_.width() / 2, 3), QColor(background));
    window_->colors().set_colors({{"menu.background", QColor("#ff0000")}});
    QApplication::processEvents();
    EXPECT_EQ(menu(0)->grab().toImage().pixelColor(image_.width() / 2, 3), QColor("#ff0000"));
    QTest::keyClick(popup(), Qt::Key_Escape);
}

TEST_F(MainWindowMenuBarTest, TheSubmenusFollowTheirMenu) {
    create_active_window();
    window_->colors().set_colors({{"menu.background", QColor("#202020")}});
    open_with_mnemonic(Qt::Key_F);
    QAction* recent = nullptr;
    for (QAction* action : menu(0)->actions()) {
        if (action->menu() && action->text().contains("Recent")) {
            recent = action;
        }
    }
    ASSERT_NE(recent, nullptr);
    recent->menu()->popup(menu(0)->mapToGlobal(menu(0)->actionGeometry(recent).topRight()));
    QApplication::processEvents();
    const QImage image = recent->menu()->grab().toImage();
    EXPECT_EQ(image.pixelColor(image.width() / 2, 3), QColor("#202020"));
    recent->menu()->close();
    QTest::keyClick(popup(), Qt::Key_Escape);
}

TEST_F(MainWindowMenuBarTest, MenusThatDoNotFitCollapseIntoTheExtensionMenu) {
    create_active_window();
    const QMenuBar* bar = window_->menu_bar();
    const auto extension_shown = [&] {
        for (const QToolButton* button : bar->findChildren<QToolButton*>()) {
            if (button->isVisible()) {
                return true;
            }
        }
        return false;
    };
    window_->resize(1000, 600);
    QApplication::processEvents();
    EXPECT_FALSE(extension_shown());

    window_->resize(420, 600);
    QApplication::processEvents();
    EXPECT_TRUE(extension_shown());
    EXPECT_LE(bar->x() + bar->width(), window_->title_bar()->minimize_button()->x());
}

TEST_F(MainWindowTitleBarTest, TheSystemsFrameReturnsWhenTheWindowSystemCannotMoveTheWindow) {
    create_window();
    ASSERT_TRUE(window_->has_custom_title_bar());
    QMenuBar* menu_bar = window_->menu_bar();
    // The offscreen platform has no window manager to ask.
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(window_->width() / 2, 4),
                      window_->title_bar()->mapToGlobal(QPointF(window_->width() / 2, 4)),
                      Qt::LeftButton, Qt::LeftButton, Qt::NoModifier);
    QApplication::sendEvent(window_->title_bar(), &press);
    QApplication::processEvents();

    EXPECT_FALSE(window_->has_custom_title_bar());
    EXPECT_FALSE(window_->windowFlags().testFlag(Qt::FramelessWindowHint));
    EXPECT_FALSE(window_->workbench()->is_visible(Part::title_bar));
    EXPECT_EQ(window_->menu_bar(), menu_bar);
    EXPECT_EQ(menu_bar->parentWidget(), window_.get());
    EXPECT_TRUE(window_->isVisible());
    EXPECT_EQ(menu_bar->actions().size(), 8);
}

TEST_F(MainWindowTitleBarTest, TheSystemsFrameReturnsWhenTheWindowSystemCannotResizeTheWindow) {
    create_window();
    ASSERT_TRUE(window_->has_custom_title_bar());
    QMouseEvent press(QEvent::MouseButtonPress, QPointF(2, 300),
                      window_->mapToGlobal(QPointF(2, 300)), Qt::LeftButton, Qt::LeftButton,
                      Qt::NoModifier);
    QApplication::sendEvent(window_->view(), &press);
    QApplication::processEvents();
    EXPECT_FALSE(window_->has_custom_title_bar());
}

TEST_F(MainWindowTest, TheMenuBarHasVSCodesMenus) {
    create_window();
    QStringList titles;
    for (const QAction* top : window_->menu_bar()->actions()) {
        titles << top->text();
    }
    EXPECT_EQ(titles, (QStringList{"&File", "&Edit", "&Selection", "&View", "&Go", "Run",
                                   "&Terminal", "&Help"}));
}

TEST_F(MainWindowTest, AnItemWhoseCommandDoesNotExistIsShownDisabled) {
    create_window();
    ASSERT_EQ(window_->commands().find("workbench.action.debug.start"), nullptr);
    QAction* start = menu_action("workbench.action.debug.start");
    ASSERT_NE(start, nullptr);
    EXPECT_FALSE(start->isEnabled());
    EXPECT_EQ(start->text(), "&Start Debugging");
    EXPECT_TRUE(start->toolTip().contains("not available yet")) << start->toolTip().toStdString();
    EXPECT_TRUE(menu_action("workbench.action.files.save")->isEnabled());
}

TEST_F(MainWindowTest, RegisteringACommandEnablesItsMenuItem) {
    create_window();
    ASSERT_FALSE(menu_action("workbench.action.debug.start")->isEnabled());

    int runs = 0;
    window_->commands().add("workbench.action.debug.start", "Start Debugging",
                            [&runs](const json&) { ++runs; });
    QAction* start = menu_action("workbench.action.debug.start");
    ASSERT_NE(start, nullptr);
    EXPECT_TRUE(start->isEnabled());
    start->trigger();
    EXPECT_EQ(runs, 1);
}

TEST_F(MainWindowTest, SubmenusHoldTheirItems) {
    create_window();
    QAction* reopen = menu_action("workbench.action.reopenClosedEditor");
    ASSERT_NE(reopen, nullptr);
    const auto* recent = qobject_cast<QMenu*>(reopen->associatedObjects().value(0));
    ASSERT_NE(recent, nullptr);
    EXPECT_EQ(recent->menuAction()->text(), "Open &Recent");
}

TEST_F(MainWindowTest, MenuEntriesAreHiddenByTheirWhenClauses) {
    create_window();
    EXPECT_EQ(menu_action("workbench.action.closeFolder"), nullptr);
    EXPECT_EQ(menu_action("workbench.action.toggleConfirmBeforeClose"), nullptr);
    EXPECT_NE(menu_action("workbench.action.files.openFolder"), nullptr);
}

TEST_F(MainWindowTest, ExtensionsCanRunEditorCommandsByTheirId) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto ids = window_->bridge().host()->commands().command_ids();
    EXPECT_NE(std::find(ids.begin(), ids.end(), "undo"), ids.end());

    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc").string())));
    type("X");
    ASSERT_EQ(current_text(), "Xabc");
    EXPECT_EQ(run("anvil.docs.execute", json::array({"undo"})), nullptr);
    EXPECT_EQ(current_text(), "abc");

    run("anvil.docs.execute", json::array({"cursorRight", "ignored", 1}));
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{1, 1}));
}

// --- command palette ---

TEST_F(MainWindowTest, TheCommandPaletteListsTheEditorsCommandsByTitle) {
    create_window();
    EXPECT_TRUE(window_->command_palette()->isHidden());
    window_->commands().execute("workbench.action.showCommands");
    ui::QuickPick* palette = window_->command_palette();
    EXPECT_TRUE(palette->isVisible());
    EXPECT_EQ(palette->filter_field()->text(), ">");
    // `setContext` is the commands of extensions' business, and selecting the matches of the find
    // bar is its own key, so neither is on offer.
    EXPECT_EQ(palette->shown_items().size(), window_->commands().commands().size() - 2);

    std::vector<QString> titles;
    for (std::size_t i = 0; i < palette->shown_items().size(); ++i) {
        titles.push_back(palette->list()->model()->index(static_cast<int>(i), 0).data().toString());
    }
    EXPECT_NE(std::find(titles.begin(), titles.end(), "Undo"), titles.end());
    EXPECT_NE(std::find(titles.begin(), titles.end(), "Show All Commands"), titles.end());
    EXPECT_TRUE(
        std::is_sorted(titles.begin(), titles.end(), [](const QString& a, const QString& b) {
            return a.compare(b, Qt::CaseInsensitive) < 0;
        }));
}

TEST_F(MainWindowTest, TypingFiltersThePaletteAndEnterRunsTheCommand) {
    create_window();
    type("ab");
    ASSERT_EQ(current_text(), "ab");
    window_->commands().execute("workbench.action.showCommands");
    ui::QuickPick* palette = window_->command_palette();
    QTest::keyClicks(palette->filter_field(), "undo");
    ASSERT_FALSE(palette->shown_items().empty());
    EXPECT_EQ(palette->list()->model()->index(0, 0).data().toString(), "Undo");

    QTest::keyClick(palette->filter_field(), Qt::Key_Return);
    EXPECT_TRUE(palette->isHidden());
    EXPECT_EQ(current_text(), "");
}

TEST_F(MainWindowTest, TheShortcutsAndTheMenuOpenThePalette) {
    create_window();
    window_->activateWindow();
    EXPECT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();

    QTest::keyClick(window_->view(), Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_TRUE(window_->command_palette()->isVisible());
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Escape);
    EXPECT_TRUE(window_->command_palette()->isHidden());

    QTest::keyClick(window_->view(), Qt::Key_F1);
    EXPECT_TRUE(window_->command_palette()->isVisible());
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Escape);

    QAction* menu_item = menu_action("workbench.action.showCommands");
    ASSERT_NE(menu_item, nullptr);
    menu_item->trigger();
    EXPECT_TRUE(window_->command_palette()->isVisible());
}

TEST_F(MainWindowTest, EscapeClosesThePaletteAndTheEditorKeepsTheFocus) {
    create_window();
    window_->activateWindow();
    EXPECT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    ASSERT_TRUE(window_->view()->hasFocus());

    window_->commands().execute("workbench.action.showCommands");
    EXPECT_FALSE(window_->view()->hasFocus());
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Escape);
    EXPECT_TRUE(window_->view()->hasFocus());
}

TEST_F(MainWindowTest, RecentlyUsedCommandsComeFirstInThePalette) {
    create_window();
    const auto first_title = [&] {
        return window_->command_palette()->list()->model()->index(0, 0).data().toString();
    };
    window_->commands().execute("workbench.action.showCommands");
    EXPECT_EQ(first_title(), first_command_title());
    QTest::keyClicks(window_->command_palette()->filter_field(), "select all");
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Return);

    window_->commands().execute("workbench.action.showCommands");
    EXPECT_EQ(first_title(), "Select All");
    QTest::keyClicks(window_->command_palette()->filter_field(), "redo");
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Return);

    window_->commands().execute("workbench.action.showCommands");
    EXPECT_EQ(first_title(), "Redo");
    EXPECT_EQ(window_->command_palette()->list()->model()->index(1, 0).data().toString(),
              "Select All");
}

TEST_F(MainWindowTest, TheCommandPaletteShowsAMessageWhenNoCommandMatches) {
    create_window();
    window_->commands().execute("workbench.action.showCommands");
    QTest::keyClicks(window_->command_palette()->filter_field(), "qqqqzz");
    EXPECT_TRUE(window_->command_palette()->shown_items().empty());
    bool shown = false;
    for (const QLabel* label : window_->command_palette()->findChildren<QLabel*>()) {
        shown = shown || (label->text() == "No matching commands" && label->isVisible());
    }
    EXPECT_TRUE(shown);
}

TEST_F(MainWindowTest, ExtensionCommandsAreInThePaletteByTitleAndRunFromIt) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "ab\ncd").string())));
    window_->commands().execute("workbench.action.showCommands");
    ui::QuickPick* palette = window_->command_palette();
    QTest::keyClicks(palette->filter_field(), "Anvil: Replace Two");
    ASSERT_FALSE(palette->shown_items().empty());
    EXPECT_EQ(palette->list()->model()->index(0, 0).data().toString(), "Anvil: Replace Two");

    QTest::keyClick(palette->filter_field(), Qt::Key_Return);
    ASSERT_TRUE(wait_until([&] { return current_text() == "Xb\nd"; })) << current_text();
}

TEST_F(MainWindowTest, AFailingCommandRunFromThePaletteIsReportedInTheStatusBar) {
    create_window(true);
    if (!window_) {
        return;
    }
    window_->commands().execute("workbench.action.showCommands");
    ui::QuickPick* palette = window_->command_palette();
    QTest::keyClicks(palette->filter_field(), "Anvil: Open");
    ASSERT_FALSE(palette->shown_items().empty());
    ASSERT_EQ(palette->list()->model()->index(0, 0).data().toString(), "Anvil: Open");
    QTest::keyClick(palette->filter_field(), Qt::Key_Return);
    // The command needs a path it is not given, so it throws in the extension host.
    EXPECT_TRUE(wait_until([&] {
        return window_->status_bar().message().contains("anvil.docs.open failed");
    })) << window_->status_bar().message().toStdString();
}

TEST_F(MainWindowTest, NoCommandPaletteOpensOrRunsWhileADialogIsOpen) {
    create_window();
    type("ab");
    QMessageBox box(window_.get());
    bool checked = false;
    QTimer::singleShot(50, &box, [&] {
        window_->commands().execute("workbench.action.showCommands");
        EXPECT_TRUE(window_->command_palette()->isHidden());
        checked = true;
        box.accept();
    });
    box.exec();
    ASSERT_TRUE(checked);

    // A choice made while a dialog is open does not run.
    window_->commands().execute("workbench.action.showCommands");
    QTest::keyClicks(window_->command_palette()->filter_field(), "undo");
    QMessageBox second(window_.get());
    QTimer::singleShot(50, &second, [&] {
        QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Return);
        second.accept();
    });
    second.exec();
    EXPECT_EQ(current_text(), "ab");
}

TEST_F(MainWindowTest, RendersTheCommandPalette) {
    create_window();
    ASSERT_TRUE(window_->open_file(
        QString::fromStdString(write("sample.txt", "hello, world\nsecond line\n").string())));
    window_->commands().execute("workbench.action.showCommands");
    QTest::keyClicks(window_->command_palette()->filter_field(), "se");
    QApplication::processEvents();
    const QImage image = window_->grab().toImage();
    EXPECT_GT(image.width(), 100);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/command_palette.png");
    }
}

// --- colors ---

TEST_F(MainWindowTest, WithoutThemesTheWorkbenchColorsFollowTheWindowsPalette) {
    themes_directory_ = scratch_ / "no-themes";
    create_window();
    QPalette palette = window_->palette();
    EXPECT_EQ(window_->colors().color("statusBar.background"), palette.color(QPalette::Window));

    palette.setColor(QPalette::Window, QColor("#4466aa"));
    palette.setColor(QPalette::Base, QColor("#aa6644"));
    window_->setPalette(palette);
    EXPECT_EQ(window_->colors().color("statusBar.background"), QColor("#4466aa"));
    EXPECT_EQ(window_->colors().color("editor.background"), QColor("#aa6644"));
}

TEST_F(MainWindowTest, TheCommandPaletteTakesItsColorsFromTheWorkbench) {
    create_window();
    window_->commands().execute("workbench.action.showCommands");
    window_->colors().set_colors({{"quickInput.background", QColor("#204060")}});
    QApplication::processEvents();
    const QImage image = window_->command_palette()->grab().toImage();
    EXPECT_EQ(image.pixelColor(image.width() / 2, image.height() - 3), QColor("#204060"));
}

// --- workbench ---

TEST_F(MainWindowTest, TheWindowIsAWorkbenchWithTheEditorInItsEditorArea) {
    create_window();
    ASSERT_NE(window_->workbench(), nullptr);
    EXPECT_EQ(window_->centralWidget(), window_->workbench());
    EXPECT_TRUE(window_->workbench()->isAncestorOf(window_->view()));
    EXPECT_TRUE(window_->workbench()->isAncestorOf(window_->tab_strip()));
    EXPECT_TRUE(window_->workbench()->isAncestorOf(window_->find_bar()));

    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::sidebar));
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::panel));
    EXPECT_NE(window_->view_containers().find("workbench.view.explorer"), nullptr);
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::activity_bar));
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::status_bar));
    EXPECT_GT(window_->workbench()->size(ui::Part::status_bar), 0);
}

TEST_F(MainWindowTest, TheViewMenuTogglesTheSidebarAndThePanel) {
    create_window();
    QAction* sidebar = menu_action("workbench.action.toggleSidebarVisibility");
    ASSERT_NE(sidebar, nullptr);
    EXPECT_TRUE(sidebar->text().endsWith("\tCtrl+B")) << sidebar->text().toStdString();
    const auto* appearance = qobject_cast<QMenu*>(sidebar->associatedObjects().value(0));
    ASSERT_NE(appearance, nullptr);
    QAction* panel =
        find_command_action(const_cast<QMenu*>(appearance), "workbench.action.togglePanel");
    ASSERT_NE(panel, nullptr);
    EXPECT_TRUE(panel->text().endsWith("\tCtrl+J")) << panel->text().toStdString();

    const int editor_width = window_->view()->width();
    sidebar->trigger();
    QApplication::processEvents();
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::sidebar));
    EXPECT_LT(window_->view()->width(), editor_width);
    panel->trigger();
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::panel));

    sidebar->trigger();
    panel->trigger();
    QApplication::processEvents();
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::sidebar));
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::panel));
    EXPECT_EQ(window_->view()->width(), editor_width);
}

TEST_F(MainWindowTest, TheShortcutsAndTheCommandsToggleTheParts) {
    create_window();
    window_->activateWindow();
    EXPECT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();

    QTest::keyClick(window_->view(), Qt::Key_B, Qt::ControlModifier);
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::sidebar));
    QTest::keyClick(window_->view(), Qt::Key_J, Qt::ControlModifier);
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::panel));

    window_->commands().execute("workbench.action.toggleSidebarVisibility");
    window_->commands().execute("workbench.action.togglePanel");
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::sidebar));
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::panel));

    window_->commands().execute("workbench.action.toggleActivityBarVisibility");
    EXPECT_EQ(window_->settings().editor().activity_bar_location,
              core::ActivityBarLocation::hidden);
    window_->commands().execute("workbench.action.toggleActivityBarVisibility");
    EXPECT_EQ(window_->settings().editor().activity_bar_location,
              core::ActivityBarLocation::standard);
}

TEST_F(MainWindowTest, TheWorkbenchPartsFollowTheWorkbenchColors) {
    create_window();
    window_->workbench()->set_visible(ui::Part::sidebar, true);
    window_->colors().set_colors({{"sideBar.background", QColor("#224466")}});
    QApplication::processEvents();
    QWidget* sidebar = window_->workbench()->sidebar();
    const QImage image = sidebar->grab().toImage();
    EXPECT_EQ(image.pixelColor(sidebar->width() / 2, sidebar->height() / 2), QColor("#224466"));
}

TEST_F(MainWindowTest, RendersTheWindowWithTheSidebarAndThePanelShown) {
    create_window();
    ASSERT_TRUE(window_->open_file(
        QString::fromStdString(write("sample.txt", "hello, world\nsecond line\n").string())));
    window_->workbench()->set_visible(ui::Part::activity_bar, true);
    window_->workbench()->set_visible(ui::Part::sidebar, true);
    window_->workbench()->set_visible(ui::Part::panel, true);
    QApplication::processEvents();
    const QImage image = window_->grab().toImage();
    EXPECT_GT(image.width(), 100);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/main_window_workbench.png");
    }
}

// --- view containers ---

TEST_F(MainWindowTest, ARegisteredViewContainerShowsTheActivityBarAndOpensInTheSidebar) {
    create_window();
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::activity_bar));
    window_->view_containers().remove("workbench.view.explorer");
    QApplication::processEvents();
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::activity_bar));

    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::black);
    int created = 0;
    ui::ViewContainer container;
    container.id = "workbench.view.explorer";
    container.title = "Explorer";
    container.icon = QIcon(pixmap);
    container.create = [&] {
        ++created;
        return new QLabel("files");
    };
    window_->view_containers().add(std::move(container));
    QApplication::processEvents();
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::activity_bar));
    EXPECT_EQ(created, 0);

    const int editor_width = window_->view()->width();
    window_->sidebar()->activate("workbench.view.explorer");
    QApplication::processEvents();
    EXPECT_EQ(created, 1);
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::sidebar));
    EXPECT_EQ(window_->sidebar()->title(), "EXPLORER");
    EXPECT_LT(window_->view()->width(), editor_width);

    window_->commands().execute("workbench.action.toggleSidebarVisibility");
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::sidebar));
    window_->commands().execute("workbench.action.toggleSidebarVisibility");
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::sidebar));
    EXPECT_EQ(window_->sidebar()->active_container(), "workbench.view.explorer");
    EXPECT_EQ(created, 1);
}

TEST_F(MainWindowTest, TheTabKeyInsertsATabWhileTheSidebarAndThePanelAreOpen) {
    create_window();
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::black);
    ui::ViewContainer explorer;
    explorer.id = "workbench.view.explorer";
    explorer.title = "Explorer";
    explorer.icon = QIcon(pixmap);
    explorer.create = [] { return new QLabel("files"); };
    window_->view_containers().add(std::move(explorer));
    ui::ViewContainer output;
    output.id = "workbench.panel.output";
    output.title = "Output";
    output.location = ui::ViewContainerLocation::panel;
    output.create = [] { return new QLabel("log"); };
    window_->view_containers().add(std::move(output));
    window_->show();
    window_->sidebar()->activate("workbench.view.explorer");
    window_->commands().execute("workbench.action.togglePanel");
    QApplication::processEvents();
    ASSERT_TRUE(window_->workbench()->is_visible(ui::Part::sidebar));
    ASSERT_TRUE(window_->workbench()->is_visible(ui::Part::panel));

    window_->view()->setFocus();
    ASSERT_TRUE(window_->view()->hasFocus());
    QTest::keyClick(window_->view(), Qt::Key_Tab);
    EXPECT_NE(current_text(), "");
    EXPECT_TRUE(window_->view()->hasFocus());
    QTest::keyClick(window_->view(), Qt::Key_Backtab, Qt::ShiftModifier);
    EXPECT_TRUE(window_->view()->hasFocus());
}

TEST_F(MainWindowTest, APanelContainerOpensInThePanelAndTheCommandsMaximizeIt) {
    create_window();
    int created = 0;
    ui::ViewContainer container;
    container.id = "workbench.panel.output";
    container.title = "Output";
    container.location = ui::ViewContainerLocation::panel;
    // Before the Problems view, so that it is the one that the panel opens with.
    container.order = -1;
    container.create = [&] {
        ++created;
        return new QLabel("log");
    };
    window_->view_containers().add(std::move(container));
    QApplication::processEvents();
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::panel));
    EXPECT_EQ(window_->sidebar()->activity_bar().button_count(), 1U);
    EXPECT_EQ(created, 0);

    window_->commands().execute("workbench.action.togglePanel");
    QApplication::processEvents();
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::panel));
    EXPECT_EQ(window_->panel()->active_container(), "workbench.panel.output");
    EXPECT_EQ(created, 1);

    window_->commands().execute("workbench.action.toggleMaximizedPanel");
    QApplication::processEvents();
    EXPECT_TRUE(window_->workbench()->is_maximized(ui::Part::panel));
    EXPECT_FALSE(window_->view()->isVisible());
    window_->commands().execute("workbench.action.toggleMaximizedPanel");
    QApplication::processEvents();
    EXPECT_FALSE(window_->workbench()->is_maximized(ui::Part::panel));
    EXPECT_TRUE(window_->view()->isVisible());
}

// --- color themes ---

TEST_F(MainWindowTest, TheDefaultThemeSeparatesTheActivityBarFromTheSideBar) {
    create_window();
    window_->workbench()->set_visible(ui::Part::activity_bar, true);
    window_->workbench()->set_visible(ui::Part::sidebar, true);
    window_->resize(900, 600);
    window_->show();
    QApplication::processEvents();
    // The whole window is drawn, so that the buttons of the activity bar are over the line.
    QWidget* bar = window_->workbench()->activity_bar();
    const QImage image = window_->grab().toImage();
    const QPoint top = bar->mapTo(window_.get(), QPoint(bar->width() - 1, 0));
    for (int y = 0; y < bar->height(); ++y) {
        ASSERT_EQ(image.pixelColor(top.x(), top.y() + y), QColor("#2A2B2C")) << y;
    }
    // The side bar reaches the line that separates it from the editor, whose side starts after it.
    QWidget* side = window_->workbench()->sidebar();
    const QPoint end = side->mapTo(window_.get(), QPoint(side->width(), side->height() / 2));
    for (int x = -4; x < 0; ++x) {
        EXPECT_EQ(image.pixelColor(end + QPoint(x, 0)), QColor("#191A1B")) << x;
    }
    EXPECT_EQ(image.pixelColor(end), QColor("#2A2B2C"));
    EXPECT_EQ(image.pixelColor(end + QPoint(1, 0)), QColor("#121314"));
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/activity_bar_border.png");
    }
}

TEST_F(MainWindowTest, TheEditorStartsInVsCodesDefaultTheme) {
    create_window();
    EXPECT_EQ(window_->themes().current(), "Dark 2026");
    EXPECT_EQ(window_->colors().color("editor.background"), QColor("#121314"));
    window_->activateWindow();
    QApplication::processEvents();
    const QImage image = window_->view()->viewport()->grab().toImage();
    EXPECT_EQ(image.pixelColor(image.width() - 5, image.height() - 5), QColor("#121314"));
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        ASSERT_TRUE(window_->open_file(QString::fromStdString(
            write("sample.txt", "hello, world\nsecond line\nthird line\n").string())));
        window_->workbench()->set_visible(ui::Part::sidebar, true);
        window_->workbench()->set_visible(ui::Part::panel, true);
        window_->view()->select_range({3, 8});
        QApplication::processEvents();
        window_->grab().toImage().save(QString::fromUtf8(directory) + "/window_dark_2026.png");
    }
}

TEST_F(MainWindowTest, TheSettingChoosesTheThemeAtStartup) {
    settings_file_ = write("settings.json", R"j({"workbench.colorTheme": "Light 2026"})j");
    create_window();
    EXPECT_EQ(window_->themes().current(), "Light 2026");
    const QImage image = window_->view()->viewport()->grab().toImage();
    EXPECT_EQ(image.pixelColor(image.width() - 5, image.height() - 5), QColor("#FFFFFF"));
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        ASSERT_TRUE(window_->open_file(QString::fromStdString(
            write("sample.txt", "hello, world\nsecond line\nthird line\n").string())));
        window_->workbench()->set_visible(ui::Part::sidebar, true);
        window_->workbench()->set_visible(ui::Part::panel, true);
        window_->view()->select_range({3, 8});
        QApplication::processEvents();
        window_->grab().toImage().save(QString::fromUtf8(directory) + "/window_light_2026.png");
    }
}

TEST_F(MainWindowTest, ChangingTheSettingSwitchesTheThemeAndKeepsTheCaretAndTheScrollPosition) {
    settings_file_ = write("settings.json", R"j({"workbench.colorTheme": "Dark 2026"})j");
    create_window();
    std::string many;
    for (int i = 0; i < 200; ++i) {
        many += "line " + std::to_string(i) + "\n";
    }
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("many.txt", many).string())));
    window_->view()->select_range({40, 44});
    window_->view()->verticalScrollBar()->setValue(300);
    const auto selections = window_->current_document()->selections();
    const int scroll = window_->view()->verticalScrollBar()->value();
    ASSERT_GT(scroll, 0);

    write("settings.json", R"j({"workbench.colorTheme": "Light Modern"})j");
    ASSERT_TRUE(wait_until([&] { return window_->themes().current() == "Light Modern"; }));
    EXPECT_EQ(window_->colors().color("editor.background"), QColor("#FFFFFF"));
    EXPECT_EQ(window_->current_document()->selections(), selections);
    EXPECT_EQ(window_->view()->verticalScrollBar()->value(), scroll);
    QApplication::processEvents();
    const QImage image = window_->view()->viewport()->grab().toImage();
    EXPECT_EQ(image.pixelColor(image.width() - 5, image.height() - 5), QColor("#FFFFFF"));
}

TEST_F(MainWindowTest, AnUnknownThemeInTheSettingsKeepsTheThemeAndIsReportedOnce) {
    settings_file_ = write("settings.json", R"j({"workbench.colorTheme": "Dark Modern"})j");
    create_window();
    ASSERT_EQ(window_->themes().current(), "Dark Modern");
    QSignalSpy failures(&window_->themes(), &ui::ThemeStore::load_failed);

    write("settings.json", R"j({"workbench.colorTheme": "Solarized"})j");
    ASSERT_TRUE(wait_until([&] { return failures.count() == 1; }));
    EXPECT_EQ(window_->themes().current(), "Dark Modern");
    EXPECT_TRUE(window_->status_bar().message().contains("Solarized"));

    window_->status_bar().clear_message();
    write("settings.json", R"j({"workbench.colorTheme": "Solarized", "editor.tabSize": 3})j");
    ASSERT_TRUE(wait_until([&] { return window_->settings().editor().tab_size == 3; }));
    EXPECT_EQ(failures.count(), 1);
}

TEST_F(MainWindowTest, AnUnknownThemeAtStartupFallsBackToTheDefaultAndIsReported) {
    settings_file_ = write("settings.json", R"j({"workbench.colorTheme": "Solarized"})j");
    create_window();
    EXPECT_EQ(window_->themes().current(), "Dark 2026");
    EXPECT_TRUE(window_->status_bar().message().contains("Solarized"));
}

TEST_F(MainWindowTest, TheEditorViewDrawsWithTheColorsOfTheTheme) {
    settings_file_ = write("settings.json", R"j({"workbench.colorTheme": "Dark Modern"})j");
    create_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc\ndef\n").string())));
    window_->view()->resize(500, 300);
    QApplication::processEvents();
    const QImage image = window_->view()->viewport()->grab().toImage();
    // Dark Modern: editor background #1F1F1F, gutter the same, and nothing of the palette's white.
    EXPECT_EQ(image.pixelColor(image.width() - 5, image.height() - 5), QColor("#1F1F1F"));
    EXPECT_EQ(image.pixelColor(2, image.height() - 5), QColor("#1F1F1F"));
}

// --- key bindings ---

class MainWindowKeysTest : public MainWindowTest {
protected:
    void create_active_window() {
        create_window();
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        ASSERT_TRUE(window_->view()->hasFocus());
    }
};

TEST_F(MainWindowKeysTest, TheKeysThatNeedNoEditorWorkInAnEmptyEditorArea) {
    untitled_if_empty_ = false;
    int folder_asked = 0;
    choose_folder_ = [&folder_asked]() -> std::optional<std::filesystem::path> {
        ++folder_asked;
        return std::nullopt;
    };
    create_window();
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    expect_no_editor();
    const auto press = [this](Qt::Key key, Qt::KeyboardModifiers modifiers) {
        QWidget* focus = window_->focusWidget() ? window_->focusWidget() : window_.get();
        QTest::keyClick(focus, key, modifiers);
        QApplication::processEvents();
    };

    press(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_TRUE(window_->command_palette()->isVisible());
    press(Qt::Key_Escape, Qt::NoModifier);

    press(Qt::Key_P, Qt::ControlModifier);
    EXPECT_TRUE(window_->command_palette()->isVisible());
    press(Qt::Key_Escape, Qt::NoModifier);

    const bool sidebar = window_->workbench()->is_visible(ui::Part::sidebar);
    press(Qt::Key_B, Qt::ControlModifier);
    EXPECT_NE(window_->workbench()->is_visible(ui::Part::sidebar), sidebar);
    const bool panel = window_->workbench()->is_visible(ui::Part::panel);
    press(Qt::Key_J, Qt::ControlModifier);
    EXPECT_NE(window_->workbench()->is_visible(ui::Part::panel), panel);

    press(Qt::Key_K, Qt::ControlModifier);
    press(Qt::Key_O, Qt::ControlModifier);
    EXPECT_TRUE(wait_until([&] { return folder_asked == 1; }));

    bool dialog = false;
    QTimer::singleShot(100, window_.get(), [&dialog] {
        if (auto* open = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
            dialog = true;
            open->reject();
        }
    });
    press(Qt::Key_O, Qt::ControlModifier);
    EXPECT_TRUE(wait_until([&] { return dialog; }));

    expect_no_editor();
    press(Qt::Key_N, Qt::ControlModifier);
    ASSERT_EQ(window_->open_document_count(), 1u);
    EXPECT_EQ(window_->current_uri().scheme, "untitled");
}

class MainWindowGroupKeysTest : public MainWindowKeysTest {
protected:
    // Three files open in the first group, and the focus on it.
    void open_files() {
        create_active_window();
        for (const char* name : {"a.txt", "b.txt", "c.txt"}) {
            ASSERT_TRUE(window_->open_file(QString::fromStdString(write(name, name).string())));
        }
    }
    std::string shown() const {
        return window_->current_uri().path.substr(window_->current_uri().path.rfind('/') + 1);
    }
    std::size_t group_count() const {
        return window_->editor_layout().group_ids().size();
    }
    void key(Qt::Key key, Qt::KeyboardModifiers modifiers) {
        QTest::keyClick(window_->view(), key, modifiers);
    }
    void chord(Qt::Key second) {
        QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
        QTest::keyClick(window_->view(), second, Qt::ControlModifier);
    }
};

// Where the groups are on the screen, found from the widgets.
class MainWindowLayoutTest : public MainWindowGroupKeysTest {
protected:
    // The top left corner and size of each group of the window, in the order the layout shows them.
    std::vector<QRect> group_rects() {
        std::vector<QRect> rects;
        for (const workbench::GroupId id : window_->editor_layout().group_ids()) {
            QWidget* widget = window_->editor_area()->group(id);
            rects.push_back(QRect(widget->mapTo(window_.get(), QPoint(0, 0)), widget->size()));
        }
        return rects;
    }
    void apply(const char* command) {
        window_->commands().execute(command);
        QApplication::processEvents();
    }
    static std::set<int> distinct(const std::vector<QRect>& rects,
                                  int (QRect::*coordinate)() const) {
        std::set<int> values;
        for (const QRect& rect : rects) {
            values.insert((rect.*coordinate)() / 8);
        }
        return values;
    }
};

TEST_F(MainWindowLayoutTest, TheColumnLayoutsPutTheGroupsSideBySideWithEqualWidths) {
    open_files();
    apply("workbench.action.editorLayoutThreeColumns");
    const auto rects = group_rects();
    ASSERT_EQ(rects.size(), 3u);
    EXPECT_EQ(distinct(rects, &QRect::top).size(), 1u);
    EXPECT_EQ(distinct(rects, &QRect::left).size(), 3u);
    for (const QRect& rect : rects) {
        EXPECT_NEAR(rect.width(), rects[0].width(), 12);
    }
    apply("workbench.action.editorLayoutSingle");
    EXPECT_EQ(group_count(), 1u);
}

TEST_F(MainWindowLayoutTest, TheRowLayoutsStackTheGroups) {
    open_files();
    apply("workbench.action.editorLayoutTwoRows");
    auto rects = group_rects();
    ASSERT_EQ(rects.size(), 2u);
    EXPECT_EQ(distinct(rects, &QRect::left).size(), 1u);
    EXPECT_EQ(distinct(rects, &QRect::top).size(), 2u);
    apply("workbench.action.editorLayoutThreeRows");
    EXPECT_EQ(group_count(), 3u);
}

TEST_F(MainWindowLayoutTest, TheGridHasTwoColumnsOfTwoRows) {
    open_files();
    apply("workbench.action.editorLayoutTwoByTwoGrid");
    const auto rects = group_rects();
    ASSERT_EQ(rects.size(), 4u);
    EXPECT_EQ(distinct(rects, &QRect::left).size(), 2u);
    EXPECT_EQ(distinct(rects, &QRect::top).size(), 2u);
}

TEST_F(MainWindowLayoutTest, TwoRowsRightAndTwoColumnsBottomHaveOneGroupAlongAnEdge) {
    open_files();
    apply("workbench.action.editorLayoutTwoRowsRight");
    auto rects = group_rects();
    ASSERT_EQ(rects.size(), 3u);
    EXPECT_GE(rects[0].height(), rects[1].height() + rects[2].height() - 12)
        << "the first group is as tall as the other two together";
    EXPECT_EQ(rects[1].left(), rects[2].left());
    EXPECT_LT(rects[1].top(), rects[2].top());
    apply("workbench.action.editorLayoutTwoColumnsBottom");
    rects = group_rects();
    ASSERT_EQ(rects.size(), 3u);
    EXPECT_GE(rects[0].width(), rects[1].width() + rects[2].width() - 12);
    EXPECT_EQ(rects[1].top(), rects[2].top());
}

TEST_F(MainWindowLayoutTest, FewerGroupsKeepEveryDocumentOpenInTheLastGroupThatStays) {
    open_files();
    apply("workbench.action.editorLayoutThreeColumns");
    window_->commands().execute("workbench.action.focusSecondEditorGroup");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("d.txt", "d").string())));
    const std::size_t documents = window_->open_document_count();
    apply("workbench.action.editorLayoutTwoColumns");
    EXPECT_EQ(group_count(), 2u);
    EXPECT_EQ(window_->open_document_count(), documents);
}

TEST_F(MainWindowLayoutTest, FlipLayoutTurnsColumnsIntoRowsWithTheShiftAltZeroKey) {
    open_files();
    apply("workbench.action.editorLayoutTwoColumns");
    ASSERT_EQ(distinct(group_rects(), &QRect::top).size(), 1u);
    key(Qt::Key_0, Qt::ShiftModifier | Qt::AltModifier);
    QApplication::processEvents();
    const auto rects = group_rects();
    EXPECT_EQ(distinct(rects, &QRect::left).size(), 1u);
    EXPECT_EQ(distinct(rects, &QRect::top).size(), 2u);
    key(Qt::Key_0, Qt::ShiftModifier | Qt::AltModifier);
    QApplication::processEvents();
    EXPECT_EQ(distinct(group_rects(), &QRect::top).size(), 1u);
}

TEST_F(MainWindowGroupKeysTest, ControlPageDownAndUpMoveThroughTheTabsAndWrap) {
    open_files();
    ASSERT_EQ(shown(), "c.txt");
    key(Qt::Key_PageDown, Qt::ControlModifier);
    EXPECT_NE(shown(), "c.txt");
    key(Qt::Key_PageUp, Qt::ControlModifier);
    EXPECT_EQ(shown(), "c.txt");
    key(Qt::Key_PageUp, Qt::ControlModifier);
    EXPECT_EQ(shown(), "b.txt");
}

TEST_F(MainWindowGroupKeysTest, TheNextEditorCrossesIntoTheNextGroupAndTheInGroupChordDoesNot) {
    open_files();
    window_->commands().execute("workbench.action.splitEditorRight");
    ASSERT_EQ(group_count(), 2u);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("d.txt", "d").string())));
    window_->commands().execute("workbench.action.focusFirstEditorGroup");
    window_->commands().execute("workbench.action.nextEditorInGroup");
    EXPECT_EQ(window_->editor_layout().focused(), window_->editor_layout().group_ids()[0]);
    window_->commands().execute("workbench.action.previousEditorInGroup");
    // The last tab of the first group, then the next editor is in the second group.
    ASSERT_EQ(shown(), "c.txt");
    window_->commands().execute("workbench.action.nextEditor");
    EXPECT_EQ(window_->editor_layout().focused(), window_->editor_layout().group_ids()[1]);
    EXPECT_EQ(shown(), "d.txt");
    window_->commands().execute("workbench.action.nextEditor");
    EXPECT_EQ(window_->editor_layout().focused(), window_->editor_layout().group_ids()[0]);
    EXPECT_EQ(shown(), "Untitled-1") << "the first tab of the first group, after the last tab";
}

TEST_F(MainWindowGroupKeysTest, ControlTwoMakesTheSecondGroupAndControlOneGoesBack) {
    open_files();
    ASSERT_EQ(group_count(), 1u);
    key(Qt::Key_2, Qt::ControlModifier);
    EXPECT_EQ(group_count(), 2u);
    EXPECT_EQ(window_->editor_layout().focused(), window_->editor_layout().group_ids()[1]);
    key(Qt::Key_1, Qt::ControlModifier);
    EXPECT_EQ(window_->editor_layout().focused(), window_->editor_layout().group_ids()[0]);
    key(Qt::Key_5, Qt::ControlModifier);
    EXPECT_EQ(group_count(), 2u) << "only the group after the last one is made";
    key(Qt::Key_3, Qt::ControlModifier);
    EXPECT_EQ(group_count(), 3u);
    key(Qt::Key_2, Qt::ControlModifier);
    EXPECT_EQ(group_count(), 3u);
    EXPECT_EQ(window_->editor_layout().focused(), window_->editor_layout().group_ids()[1]);
}

TEST_F(MainWindowGroupKeysTest, TheChordsMoveTheFocusToTheGroupBesideTheFocusedOne) {
    open_files();
    key(Qt::Key_2, Qt::ControlModifier);
    const auto ids = window_->editor_layout().group_ids();
    ASSERT_EQ(ids.size(), 2u);
    chord(Qt::Key_Left);
    EXPECT_EQ(window_->editor_layout().focused(), ids[0]);
    chord(Qt::Key_Right);
    EXPECT_EQ(window_->editor_layout().focused(), ids[1]);
    chord(Qt::Key_Up);
    EXPECT_EQ(window_->editor_layout().focused(), ids[1]) << "no group above";
    window_->commands().execute("workbench.action.splitEditorDown");
    const auto three = window_->editor_layout().group_ids();
    ASSERT_EQ(three.size(), 3u);
    chord(Qt::Key_Up);
    EXPECT_EQ(window_->editor_layout().focused(), ids[1]);
    chord(Qt::Key_Down);
    EXPECT_EQ(window_->editor_layout().focused(), three[2]);
}

TEST_F(MainWindowGroupKeysTest, TheRecentlyUsedCommandsWalkBackThroughTheTabsInTheOrderOfUse) {
    open_files();
    window_->commands().execute("workbench.action.openPreviousRecentlyUsedEditor");
    EXPECT_EQ(shown(), "b.txt");
    window_->commands().execute("workbench.action.openPreviousRecentlyUsedEditor");
    EXPECT_EQ(shown(), "a.txt");
    window_->commands().execute("workbench.action.openNextRecentlyUsedEditor");
    EXPECT_EQ(shown(), "b.txt");
    window_->commands().execute("workbench.action.openNextRecentlyUsedEditorInGroup");
    EXPECT_EQ(shown(), "b.txt") << "a history of the group starts at the tab that is shown";
    window_->commands().execute("workbench.action.openPreviousRecentlyUsedEditorInGroup");
    EXPECT_NE(shown(), "b.txt");
}

TEST_F(MainWindowKeysTest, TypedCharactersAreNotTakenByTheBindings) {
    create_active_window();
    QTest::keyClicks(window_->view(), "abc ABC 123 {}[]\\/;'.,-=");
    EXPECT_EQ(current_text(), "abc ABC 123 {}[]\\/;'.,-=");
}

TEST_F(MainWindowKeysTest, TheEditingKeysRunTheirCommands) {
    create_active_window();
    type("abc");
    QTest::keyClick(window_->view(), Qt::Key_Left);
    QTest::keyClick(window_->view(), Qt::Key_Backspace);
    EXPECT_EQ(current_text(), "ac");
    QTest::keyClick(window_->view(), Qt::Key_Z, Qt::ControlModifier);
    EXPECT_EQ(current_text(), "abc");
    QTest::keyClick(window_->view(), Qt::Key_Y, Qt::ControlModifier);
    EXPECT_EQ(current_text(), "ac");
    QTest::keyClick(window_->view(), Qt::Key_Z, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(current_text(), "ac");
    QTest::keyClick(window_->view(), Qt::Key_Delete);
    EXPECT_EQ(current_text(), "a");
}

TEST_F(MainWindowKeysTest, HomeAndTheCursorHomeCommandGoToTheFirstCharacterOfTheLine) {
    create_active_window();
    type("    abc");
    QTest::keyClick(window_->view(), Qt::Key_Home);
    EXPECT_EQ(window_->current_document()->selections().primary(), core::Selection::caret(4));
    QTest::keyClick(window_->view(), Qt::Key_Home);
    EXPECT_EQ(window_->current_document()->selections().primary(), core::Selection::caret(0));
    window_->commands().execute("cursorHome");
    EXPECT_EQ(window_->current_document()->selections().primary(), core::Selection::caret(4));
    window_->commands().execute("cursorEnd");
    QTest::keyClick(window_->view(), Qt::Key_Home, Qt::ShiftModifier);
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{7, 4}));
}

TEST_F(MainWindowKeysTest, TheClipboardKeysCutCopyAndPaste) {
    create_active_window();
    type("hello");
    QTest::keyClick(window_->view(), Qt::Key_A, Qt::ControlModifier);
    QTest::keyClick(window_->view(), Qt::Key_X, Qt::ControlModifier);
    EXPECT_EQ(current_text(), "");
    EXPECT_EQ(QGuiApplication::clipboard()->text(), "hello");
    QTest::keyClick(window_->view(), Qt::Key_V, Qt::ControlModifier);
    QTest::keyClick(window_->view(), Qt::Key_V, Qt::ControlModifier);
    EXPECT_EQ(current_text(), "hellohello");
}

TEST_F(MainWindowKeysTest, ControlSSavesAndControlWClosesTheEditor) {
    create_active_window();
    const auto path = write("a.txt", "abc");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    type("X");
    QTest::keyClick(window_->view(), Qt::Key_S, Qt::ControlModifier);
    EXPECT_EQ(*platform::read_file(path), "Xabc");

    ASSERT_EQ(window_->open_document_count(), 2U);
    QTest::keyClick(window_->view(), Qt::Key_W, Qt::ControlModifier);
    EXPECT_EQ(window_->open_document_count(), 1U);
}

TEST_F(MainWindowKeysTest, ControlWClosesAnEmptyGroupAndNotTheLastOne) {
    create_active_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    QApplication::processEvents();
    ASSERT_EQ(window_->editor_area()->groups().size(), 2U);
    ASSERT_TRUE(window_->editor_area()->groups()[1]->is_empty());

    QTest::keyClick(window_->focusWidget() ? window_->focusWidget() : window_.get(), Qt::Key_W,
                    Qt::ControlModifier);
    QApplication::processEvents();
    EXPECT_EQ(window_->editor_area()->groups().size(), 1U);
    EXPECT_EQ(window_->open_document_count(), 2U);
}

TEST_F(MainWindowKeysTest, ControlWInAGroupWithTabsClosesTheTabEvenWithSeveralGroups) {
    create_active_window();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "A").string())));
    window_->commands().execute("workbench.action.splitEditor");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "B").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("c.txt", "C").string())));
    QApplication::processEvents();
    ASSERT_EQ(window_->editor_area()->groups().size(), 2U);

    QTest::keyClick(window_->view(), Qt::Key_W, Qt::ControlModifier);
    QApplication::processEvents();
    EXPECT_EQ(window_->editor_area()->groups().size(), 2U);
    EXPECT_EQ(current_text(), "B");
}

TEST_F(MainWindowKeysTest, TheFindFieldKeepsItsOwnKeys) {
    create_active_window();
    type("abc");
    QTest::keyClick(window_->view(), Qt::Key_F, Qt::ControlModifier);
    ASSERT_FALSE(window_->find_bar()->isHidden());
    QLineEdit* field = window_->find_bar()->find_field();
    ASSERT_TRUE(field->hasFocus());

    QTest::keyClicks(field, "xyz");
    EXPECT_EQ(field->text(), "xyz");
    QTest::keyClick(field, Qt::Key_Left);
    QTest::keyClick(field, Qt::Key_Backspace);
    EXPECT_EQ(field->text(), "xz");
    QTest::keyClick(field, Qt::Key_A, Qt::ControlModifier);
    EXPECT_EQ(field->selectedText(), "xz");
    EXPECT_EQ(current_text(), "abc");
    EXPECT_TRUE(window_->current_document()->selections().primary().empty());
}

TEST_F(MainWindowKeysTest, FindNextAndPreviousWorkFromTheFindField) {
    create_active_window();
    type("a b a b");
    QTest::keyClick(window_->view(), Qt::Key_F, Qt::ControlModifier);
    window_->find_bar()->find_field()->clear();
    window_->find_bar()->find_field()->setText("b");
    ASSERT_EQ(window_->current_document()->selections().primary(), (core::Selection{2, 3}));
    QTest::keyClick(window_->find_bar()->find_field(), Qt::Key_F3);
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{6, 7}));
    QTest::keyClick(window_->find_bar()->find_field(), Qt::Key_F3, Qt::ShiftModifier);
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{2, 3}));
}

TEST_F(MainWindowKeysTest, ControlHOpensFindAndReplace) {
    create_active_window();
    QTest::keyClick(window_->view(), Qt::Key_H, Qt::ControlModifier);
    EXPECT_FALSE(window_->find_bar()->isHidden());
    EXPECT_TRUE(window_->find_bar()->replace_field()->isVisibleTo(window_->find_bar()));
}

TEST_F(MainWindowKeysTest, NoBindingActsWhileADialogIsOpen) {
    create_active_window();
    type("ab");
    QMessageBox box(window_.get());
    bool checked = false;
    QTimer::singleShot(50, &box, [&] {
        QTest::keyClick(&box, Qt::Key_Z, Qt::ControlModifier);
        QTest::keyClick(&box, Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
        checked = true;
        box.accept();
    });
    box.exec();
    ASSERT_TRUE(checked);
    EXPECT_EQ(current_text(), "ab");
    EXPECT_TRUE(window_->command_palette()->isHidden());
}

TEST_F(MainWindowKeysTest, TheSetContextCommandSetsAKeyThatBindingsRead) {
    create_active_window();
    auto binding = [](std::string_view keys, std::string command, std::string_view when) {
        core::Keybinding result;
        result.chord = *core::parse_key_chord(keys);
        result.command = std::move(command);
        result.when = *core::WhenExpression::parse(when);
        return result;
    };
    window_->keybindings().set_bindings(
        {binding("ctrl+j", "workbench.action.togglePanel", "myExt.armed")});

    QTest::keyClick(window_->view(), Qt::Key_J, Qt::ControlModifier);
    EXPECT_FALSE(window_->workbench()->is_visible(Part::panel));

    window_->commands().execute("setContext", json::array({"myExt.armed", true}));
    QTest::keyClick(window_->view(), Qt::Key_J, Qt::ControlModifier);
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));

    window_->commands().execute("setContext", json::array({"myExt.armed", nullptr}));
    QTest::keyClick(window_->view(), Qt::Key_J, Qt::ControlModifier);
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));
}

TEST_F(MainWindowKeysTest, AChordShowsItsProgressInTheStatusBar) {
    create_active_window();
    core::Keybinding chord;
    chord.chord = *core::parse_key_chord("ctrl+k ctrl+j");
    chord.command = "workbench.action.togglePanel";
    window_->keybindings().set_bindings({chord});

    QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
    EXPECT_EQ(window_->status_bar().message(),
              "(Ctrl+K) was pressed. Waiting for second key of chord...");
    EXPECT_FALSE(window_->workbench()->is_visible(Part::panel));
    QApplication::processEvents();
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/chord_status.png");
    }

    QTest::keyClick(window_->view(), Qt::Key_J, Qt::ControlModifier);
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));
    EXPECT_EQ(window_->status_bar().message(), "");

    QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
    QTest::keyClick(window_->view(), Qt::Key_X, Qt::ControlModifier);
    EXPECT_EQ(window_->status_bar().message(),
              "The key combination (Ctrl+K, Ctrl+X) is not a command.");
}

TEST_F(MainWindowKeysTest, CtrlKShiftEnterPinsTheActiveTabAndThenUnpinsIt) {
    create_active_window();
    for (const char* name : {"a.txt", "b.txt"}) {
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write(name, name).string())));
    }
    window_->view()->setFocus();
    const auto pinned = [this] {
        return window_->editor_layout().group(window_->editor_layout().focused())->pinned;
    };
    const auto chord = [this] {
        QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
        QTest::keyClick(window_->view(), Qt::Key_Return, Qt::ShiftModifier);
        QApplication::processEvents();
    };
    chord();
    EXPECT_EQ(pinned(), 1U);
    EXPECT_TRUE(window_->tab_strip()->tab(0).pinned);
    chord();
    EXPECT_EQ(pinned(), 0U);
}

TEST_F(MainWindowKeysTest, AnotherMessageSurvivesTheEndOfAChord) {
    create_active_window();
    core::Keybinding chord;
    chord.chord = *core::parse_key_chord("ctrl+k ctrl+j");
    chord.command = "workbench.action.togglePanel";
    window_->keybindings().set_bindings({chord});

    QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
    window_->status_bar().show_message("Saved", 0);
    QTest::keyClick(window_->view(), Qt::Key_J, Qt::ControlModifier);
    EXPECT_EQ(window_->status_bar().message(), "Saved");
}

TEST_F(MainWindowKeysTest, TheMenusShowTheShortcutsOfTheirCommands) {
    create_window();
    const auto shows = [&](const std::string& command, const QString& shortcut) {
        QAction* action = menu_action(command);
        ASSERT_NE(action, nullptr) << command;
        EXPECT_TRUE(action->text().endsWith("\t" + shortcut))
            << command << ": " << action->text().toStdString();
    };
    shows("workbench.action.files.save", "Ctrl+S");
    shows("workbench.action.files.openFile", "Ctrl+O");
    shows("undo", "Ctrl+Z");
    shows("workbench.action.showCommands", "Ctrl+Shift+P");
}

TEST_F(MainWindowKeysTest, ARebindingChangesWhatTheMenuShows) {
    create_window();
    ASSERT_TRUE(menu_action("workbench.action.files.save")->text().endsWith("\tCtrl+S"));
    core::Keybinding rebound;
    rebound.chord = *core::parse_key_chord("ctrl+alt+s");
    rebound.command = "workbench.action.files.save";
    window_->keybindings().set_bindings({rebound});

    QAction* save = menu_action("workbench.action.files.save");
    ASSERT_NE(save, nullptr);
    EXPECT_TRUE(save->text().endsWith("\tCtrl+Alt+S")) << save->text().toStdString();
}

TEST_F(MainWindowKeysTest, AUserBindingOverridesADefaultOneAndTheMenuFollows) {
    keybindings_file_ = write(
        "keybindings.json", R"j([{"key": "ctrl+s", "command": "workbench.action.togglePanel"}])j");
    create_active_window();
    const auto path = write("a.txt", "abc");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    ASSERT_FALSE(window_->workbench()->is_visible(Part::panel));
    type("X");

    QTest::keyClick(window_->view(), Qt::Key_S, Qt::ControlModifier);
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));
    EXPECT_EQ(*platform::read_file(path), "abc");

    EXPECT_EQ(menu_action("workbench.action.files.save")->text(), "&Save");
    EXPECT_TRUE(menu_action("workbench.action.togglePanel")->text().endsWith("\tCtrl+S"))
        << menu_action("workbench.action.togglePanel")->text().toStdString();
}

TEST_F(MainWindowKeysTest, AUserRemovalTakesADefaultBindingAway) {
    keybindings_file_ =
        write("keybindings.json",
              R"j([{"key": "ctrl+b", "command": "-workbench.action.toggleSidebarVisibility"}])j");
    create_active_window();
    const bool shown = window_->workbench()->is_visible(Part::sidebar);

    QTest::keyClick(window_->view(), Qt::Key_B, Qt::ControlModifier);
    EXPECT_EQ(window_->workbench()->is_visible(Part::sidebar), shown);
    EXPECT_FALSE(menu_action("workbench.action.toggleSidebarVisibility")->text().contains('\t'));
}

TEST_F(MainWindowKeysTest, AUserBindingHasItsWhenAndItsArguments) {
    keybindings_file_ = write("keybindings.json",
                              R"j([{"key": "ctrl+alt+j", "command": "workbench.action.togglePanel",
              "when": "editorTextFocus"}])j");
    create_active_window();

    window_->find_bar()->show();
    window_->find_bar()->find_field()->setFocus();
    QTest::keyClick(window_->find_bar()->find_field(), Qt::Key_J,
                    Qt::ControlModifier | Qt::AltModifier);
    EXPECT_FALSE(window_->workbench()->is_visible(Part::panel));

    window_->view()->setFocus();
    QTest::keyClick(window_->view(), Qt::Key_J, Qt::ControlModifier | Qt::AltModifier);
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));
}

TEST_F(MainWindowKeysTest, AFileThatAppearsLaterIsAppliedAndTheMenuFollows) {
    keybindings_file_ = scratch_ / "keybindings.json";
    create_active_window();
    QTest::keyClick(window_->view(), Qt::Key_Y, Qt::ControlModifier | Qt::AltModifier);
    EXPECT_FALSE(window_->workbench()->is_visible(Part::panel));

    write("keybindings.json",
          R"j([{"key": "ctrl+alt+y", "command": "workbench.action.togglePanel"}])j");
    ASSERT_TRUE(wait_until([&] {
        return menu_action("workbench.action.togglePanel")->text().endsWith("\tCtrl+Alt+Y");
    }));
    QTest::keyClick(window_->view(), Qt::Key_Y, Qt::ControlModifier | Qt::AltModifier);
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));

    std::filesystem::remove(keybindings_file_);
    ASSERT_TRUE(wait_until(
        [&] { return menu_action("workbench.action.togglePanel")->text().endsWith("\tCtrl+J"); }));
}

TEST_F(MainWindowKeysTest, AFileWithASyntaxErrorKeepsTheBindingsAndSaysSo) {
    keybindings_file_ =
        write("keybindings.json",
              R"j([{"key": "ctrl+alt+y", "command": "workbench.action.togglePanel"}])j");
    create_active_window();

    write("keybindings.json", "[{");
    ASSERT_TRUE(wait_until(
        [&] { return window_->status_bar().message().startsWith("Key bindings not applied"); }));
    EXPECT_TRUE(window_->status_bar().message().contains("keybindings.json:"));
    QTest::keyClick(window_->view(), Qt::Key_Y, Qt::ControlModifier | Qt::AltModifier);
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));
}

TEST_F(MainWindowKeysTest, AChordInProgressEndsWhenTheFileChanges) {
    keybindings_file_ =
        write("keybindings.json",
              R"j([{"key": "ctrl+k ctrl+u", "command": "workbench.action.togglePanel"}])j");
    create_active_window();

    QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
    ASSERT_TRUE(window_->status_bar().message().startsWith("(Ctrl+K)"));
    write("keybindings.json",
          R"j([{"key": "ctrl+k ctrl+u", "command": "workbench.action.togglePanel"},
               {"key": "f9", "command": "workbench.action.togglePanel"}])j");
    ASSERT_TRUE(wait_until([&] { return window_->status_bar().message().isEmpty(); }));
    QTest::keyClick(window_->view(), Qt::Key_U, Qt::ControlModifier);
    EXPECT_FALSE(window_->workbench()->is_visible(Part::panel));
}

// --- several cursors ---

class MainWindowOccurrencesTest : public MainWindowKeysTest {
protected:
    void open_text(const std::string& text) {
        create_active_window();
        type(QString::fromStdString(text));
    }

    void put_caret(std::size_t offset) {
        ASSERT_TRUE(window_->current_document()
                        ->set_selections(core::SelectionSet::from({core::Selection::caret(offset)}))
                        .has_value());
        window_->view()->document_changed_elsewhere();
    }

    void ctrl(Qt::Key key, Qt::KeyboardModifiers more = Qt::NoModifier) {
        QTest::keyClick(window_->view(), key, Qt::ControlModifier | more);
    }

    std::vector<core::Selection> selections() const {
        return window_->current_document()->selections().all();
    }
};

class MainWindowLinesTest : public MainWindowOccurrencesTest {
protected:
    void open_lines(const std::string& text) {
        create_active_window();
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write("lines.txt", text).string())));
        window_->view()->setFocus();
    }
};

TEST_F(MainWindowLinesTest, ShiftAltDownAndUpAddCursorsAndTypingEditsEveryLine) {
    open_lines("abc\ndef\nghi");
    put_caret(1);
    QTest::keyClick(window_->view(), Qt::Key_Down, Qt::ShiftModifier | Qt::AltModifier);
    QTest::keyClick(window_->view(), Qt::Key_Down, Qt::ShiftModifier | Qt::AltModifier);
    EXPECT_EQ(selections(),
              (std::vector<core::Selection>{core::Selection::caret(1), core::Selection::caret(5),
                                            core::Selection::caret(9)}));
    type("-");
    EXPECT_EQ(current_text(), "a-bc\nd-ef\ng-hi");
}

TEST_F(MainWindowLinesTest, CtrlShiftUpIsTheSecondKeyOfAddCursorAbove) {
    open_lines("abc\ndef");
    put_caret(5);
    QTest::keyClick(window_->view(), Qt::Key_Up, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(selections(),
              (std::vector<core::Selection>{core::Selection::caret(1), core::Selection::caret(5)}));
}

TEST_F(MainWindowLinesTest, ShiftAltIPutsACaretAtTheEndOfEachSelectedLine) {
    open_lines("ab\ncd\nef");
    ASSERT_TRUE(window_->current_document()
                    ->set_selections(core::SelectionSet::from({core::Selection{1, 7}}))
                    .has_value());
    window_->view()->document_changed_elsewhere();
    QTest::keyClick(window_->view(), Qt::Key_I, Qt::ShiftModifier | Qt::AltModifier);
    EXPECT_EQ(selections(),
              (std::vector<core::Selection>{core::Selection::caret(2), core::Selection::caret(5),
                                            core::Selection::caret(7)}));
}

TEST_F(MainWindowLinesTest, AddPreviousOccurrenceSelectsTheWordThenAddsTheMatchesBeforeIt) {
    open_lines("foo bar foo baz foo");
    put_caret(17);
    window_->commands().execute("editor.action.addSelectionToPreviousFindMatch");
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{16, 19}}));
    window_->commands().execute("editor.action.addSelectionToPreviousFindMatch");
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{8, 11}, {16, 19}}));
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{8, 11}));
    window_->commands().execute("editor.action.addSelectionToPreviousFindMatch");
    window_->commands().execute("editor.action.addSelectionToPreviousFindMatch");
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {8, 11}, {16, 19}}))
        << "every match is taken";
}

TEST_F(MainWindowLinesTest, AltUpAndAltDownMoveTheLineAndEachMoveIsOneUndoStep) {
    open_lines("a\nb\nc\nd");
    put_caret(2);
    QTest::keyClick(window_->view(), Qt::Key_Down, Qt::AltModifier);
    EXPECT_EQ(current_text(), "a\nc\nb\nd");
    EXPECT_EQ(selections(), (std::vector<core::Selection>{core::Selection::caret(4)}));
    QTest::keyClick(window_->view(), Qt::Key_Down, Qt::AltModifier);
    EXPECT_EQ(current_text(), "a\nc\nd\nb");
    QTest::keyClick(window_->view(), Qt::Key_Up, Qt::AltModifier);
    EXPECT_EQ(current_text(), "a\nc\nb\nd");
    window_->view()->undo();
    EXPECT_EQ(current_text(), "a\nc\nd\nb");
    window_->view()->undo();
    EXPECT_EQ(current_text(), "a\nc\nb\nd");
}

TEST_F(MainWindowLinesTest, TheCopyKeysCopyTheLineUpOrDown) {
    open_lines("a\nb\nc");
    put_caret(2);
    // VS Code's Linux keys add Ctrl to Shift+Alt, which other systems use for something else.
    QTest::keyClick(window_->view(), Qt::Key_Down,
                    Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
    EXPECT_EQ(current_text(), "a\nb\nb\nc");
    EXPECT_EQ(selections(), (std::vector<core::Selection>{core::Selection::caret(4)}));
    QTest::keyClick(window_->view(), Qt::Key_Up,
                    Qt::ControlModifier | Qt::AltModifier | Qt::ShiftModifier);
    EXPECT_EQ(current_text(), "a\nb\nb\nb\nc");
    EXPECT_EQ(selections(), (std::vector<core::Selection>{core::Selection::caret(4)}));
}

TEST_F(MainWindowLinesTest,
       DuplicateSelectionCopiesTheTextOrTheLineAndTheCommandsWorkOnEveryCursor) {
    open_lines("one\ntwo");
    ASSERT_TRUE(window_->current_document()
                    ->set_selections(core::SelectionSet::from({core::Selection{0, 3}}))
                    .has_value());
    window_->view()->document_changed_elsewhere();
    window_->commands().execute("editor.action.duplicateSelection");
    EXPECT_EQ(current_text(), "oneone\ntwo");
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{3, 6}}));
    put_caret(8);
    window_->commands().execute("editor.action.duplicateSelection");
    EXPECT_EQ(current_text(), "oneone\ntwo\ntwo");
    EXPECT_EQ(selections(), (std::vector<core::Selection>{core::Selection::caret(12)}));

    ASSERT_TRUE(window_->current_document()
                    ->set_selections(core::SelectionSet::from(
                        {core::Selection::caret(1), core::Selection::caret(8)}))
                    .has_value());
    window_->view()->document_changed_elsewhere();
    window_->commands().execute("editor.action.moveLinesDownAction");
    EXPECT_EQ(current_text(), "two\noneone\ntwo");
}

TEST_F(MainWindowOccurrencesTest,
       ControlDSelectsTheWordThenAddsTheNextOccurrencesAndTypingRenamesThemAll) {
    open_text("foo bar foo baz foo");
    put_caret(1);
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}}));
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {8, 11}}));
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{8, 11}));
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {8, 11}, {16, 19}}));

    type("qux");
    EXPECT_EQ(current_text(), "qux bar qux baz qux");
}

TEST_F(MainWindowOccurrencesTest, ControlDWrapsAroundAndStopsWhenEveryOccurrenceIsSelected) {
    open_text("foo bar foo");
    put_caret(9);
    ctrl(Qt::Key_D);
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {8, 11}}));
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{0, 3}));
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {8, 11}}));
}

TEST_F(MainWindowOccurrencesTest, TheSearchOfALoneCaretKeepsMatchingWholeWordsAcrossPresses) {
    open_text("foo foobar foo");
    put_caret(1);
    ctrl(Qt::Key_D);
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {11, 14}}));
}

TEST_F(MainWindowOccurrencesTest, ASelectionSearchesItsTextWithTheFindBarsOptions) {
    open_text("foo foobar Foo foo");
    ctrl(Qt::Key_Home);
    QTest::keyClick(window_->view(), Qt::Key_Right, Qt::ShiftModifier);
    QTest::keyClick(window_->view(), Qt::Key_Right, Qt::ShiftModifier);
    QTest::keyClick(window_->view(), Qt::Key_Right, Qt::ShiftModifier);
    ASSERT_EQ(selections(), (std::vector<core::Selection>{{0, 3}}));
    ctrl(Qt::Key_D);
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{4, 7}));

    put_caret(0);
    QTest::keyClick(window_->view(), Qt::Key_Right, Qt::ShiftModifier | Qt::ControlModifier);
    window_->commands().execute("actions.find");
    window_->find_bar()->match_case_button()->setChecked(true);
    window_->find_bar()->whole_word_button()->setChecked(true);
    window_->view()->setFocus();
    ASSERT_EQ(selections(), (std::vector<core::Selection>{{0, 3}}));
    ctrl(Qt::Key_D);
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{15, 18}));
}

TEST_F(MainWindowOccurrencesTest, MovingTheCaretEndsTheSearch) {
    open_text("foo foobar foo");
    put_caret(1);
    ctrl(Qt::Key_D);
    QTest::keyClick(window_->view(), Qt::Key_Left);
    QTest::keyClick(window_->view(), Qt::Key_Left);
    ASSERT_EQ(selections(), (std::vector<core::Selection>{{0, 0}}));
    ctrl(Qt::Key_D);
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {11, 14}}));
}

TEST_F(MainWindowOccurrencesTest, LeavingTheEditorEndsTheSearch) {
    open_text("foo foobar foo");
    put_caret(1);
    ctrl(Qt::Key_D);
    window_->commands().execute("actions.find");
    window_->view()->setFocus();
    ASSERT_EQ(selections(), (std::vector<core::Selection>{{0, 3}}));
    // The selection is searched with the find bar's options now, not as a whole word.
    ctrl(Qt::Key_D);
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{4, 7}));
}

TEST_F(MainWindowOccurrencesTest, ACaretOutsideAWordDoesNothing) {
    open_text("foo  bar");
    put_caret(4);
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{4, 4}}));
}

TEST_F(MainWindowOccurrencesTest, SelectionsOfDifferentTextGrowToTheirWordsFirst) {
    open_text("foo bar foo bar");
    ASSERT_TRUE(window_->current_document()
                    ->set_selections(core::SelectionSet::from(
                        {core::Selection::caret(1), core::Selection::caret(5)}))
                    .has_value());
    window_->view()->document_changed_elsewhere();
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {4, 7}}));
    // Still two different texts: nothing to look for yet.
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {4, 7}}));
}

TEST_F(MainWindowOccurrencesTest, SeveralSelectionsOfTheSameTextSearchForIt) {
    open_text("foo bar foo foo");
    ASSERT_TRUE(window_->current_document()
                    ->set_selections(
                        core::SelectionSet::from({core::Selection{0, 3}, core::Selection{8, 11}}))
                    .has_value());
    window_->view()->document_changed_elsewhere();
    ctrl(Qt::Key_D);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {8, 11}, {12, 15}}));
}

TEST_F(MainWindowOccurrencesTest, ControlShiftLSelectsEveryOccurrenceAtOnce) {
    open_text("foo bar foo foobar foo");
    put_caret(9);
    ctrl(Qt::Key_L, Qt::ShiftModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {8, 11}, {19, 22}}));
    EXPECT_EQ(window_->current_document()->selections().primary(), (core::Selection{8, 11}));
    type("x");
    EXPECT_EQ(current_text(), "x bar x foobar x");
}

TEST_F(MainWindowOccurrencesTest,
       AltEnterInTheFindBarSelectsEveryMatchOfItsPatternAndFocusesTheEditor) {
    open_text("a1 b22 c333");
    window_->commands().execute("actions.find");
    window_->find_bar()->regex_button()->setChecked(true);
    window_->find_bar()->find_field()->setText("\\d+");
    ASSERT_FALSE(window_->find_bar()->has_error());
    ASSERT_TRUE(window_->find_bar()->find_field()->hasFocus());

    QTest::keyClick(window_->find_bar()->find_field(), Qt::Key_Return, Qt::AltModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{1, 2}, {4, 6}, {8, 11}}));
    EXPECT_TRUE(window_->view()->hasFocus());
    EXPECT_FALSE(window_->find_bar()->isHidden());
}

TEST_F(MainWindowOccurrencesTest, TheSelectAllMatchesCommandDoesNothingWhileTheFindBarIsClosed) {
    open_text("a1 b22");
    window_->commands().execute("editor.action.selectAllMatches");
    EXPECT_EQ(selections().size(), 1U);
}

TEST_F(MainWindowOccurrencesTest, ControlDInTheFindBarAddsTheNextMatchOfItsPattern) {
    open_text("one two one two one");
    put_caret(0);
    window_->commands().execute("actions.find");
    window_->find_bar()->find_field()->clear();
    window_->find_bar()->find_field()->setText("one");
    ASSERT_TRUE(window_->find_bar()->find_field()->hasFocus());
    ASSERT_EQ(selections(), (std::vector<core::Selection>{{0, 3}}));

    QTest::keyClick(window_->find_bar()->find_field(), Qt::Key_D, Qt::ControlModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{0, 3}, {8, 11}}));
    EXPECT_EQ(window_->find_bar()->find_field()->text(), "one");
}

TEST_F(MainWindowOccurrencesTest, TheFindBarsPatternWinsOverTheSelectionWhileTheBarHasTheFocus) {
    open_text("one two one two one");
    window_->commands().execute("actions.find");
    window_->find_bar()->find_field()->clear();
    window_->find_bar()->find_field()->setText("two");
    ASSERT_TRUE(window_->find_bar()->find_field()->hasFocus());
    ASSERT_TRUE(window_->current_document()
                    ->set_selections(core::SelectionSet::from({core::Selection{8, 11}}))
                    .has_value());
    window_->view()->document_changed_elsewhere();

    QTest::keyClick(window_->find_bar()->find_field(), Qt::Key_D, Qt::ControlModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{8, 11}, {12, 15}}));

    QTest::keyClick(window_->find_bar()->find_field(), Qt::Key_L,
                    Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(selections(), (std::vector<core::Selection>{{4, 7}, {12, 15}}));
}

TEST_F(MainWindowOccurrencesTest, SelectingMoreThanTheMatchLimitStopsAtItAndSaysSo) {
    open_text("");
    std::string text;
    for (int i = 0; i < 20100; ++i) {
        text += "a ";
    }
    const std::vector<core::Edit> insertion{{0, 0, text}};
    ASSERT_TRUE(window_->current_document()->apply_edits(insertion).has_value());
    window_->view()->document_changed_elsewhere();
    put_caret(0);

    ctrl(Qt::Key_L, Qt::ShiftModifier);
    EXPECT_EQ(selections().size(), 20000U);
    EXPECT_EQ(window_->status_bar().message(), "Only the first 20000 occurrences were selected");
}

TEST_F(MainWindowOccurrencesTest, RendersTheSelectedOccurrences) {
    open_text("");
    const std::vector<core::Edit> insertion{
        {0, 0, "let count = 1;\nlet total = count + count;\nreturn count;"}};
    ASSERT_TRUE(window_->current_document()->apply_edits(insertion).has_value());
    window_->view()->document_changed_elsewhere();
    put_caret(5);
    ctrl(Qt::Key_D);
    ctrl(Qt::Key_D);
    ctrl(Qt::Key_D);
    QApplication::processEvents();
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/occurrences.png");
    }
    EXPECT_EQ(selections().size(), 3U);
}

// --- extension contributions ---

TEST_F(MainWindowKeysTest, F11TogglesFullscreenAndTheViewMenuItemRunsTheSameCommand) {
    create_active_window();
    QTest::keyClick(window_->view(), Qt::Key_F11);
    QApplication::processEvents();
    EXPECT_TRUE(window_->isFullScreen());
    QAction* item = menu_action("workbench.action.toggleFullScreen");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    EXPECT_TRUE(item->text().endsWith("\tF11")) << item->text().toStdString();
    item->trigger();
    QApplication::processEvents();
    EXPECT_FALSE(window_->isFullScreen());
}

class MainWindowContributionsTest : public MainWindowTest {
protected:
    void SetUp() override {
        MainWindowTest::SetUp();
        extension_dirs_ = {ANVIL_CONTRIBUTIONS_EXTENSION};
    }

    // The labels of the palette, in the order they are shown, after it was opened with `filter`.
    std::vector<QString> palette_labels(const QString& filter = {}) {
        window_->commands().execute("workbench.action.showCommands");
        ui::QuickPick* palette = window_->command_palette();
        if (!filter.isEmpty()) {
            QTest::keyClicks(palette->filter_field(), filter);
        }
        std::vector<QString> labels;
        for (int row = 0; row < palette->list()->model()->rowCount(); ++row) {
            labels.push_back(palette->list()->model()->index(row, 0).data().toString());
        }
        return labels;
    }

    bool shows(const std::vector<QString>& labels, const QString& label) {
        return std::ranges::find(labels, label) != labels.end();
    }
};

TEST_F(MainWindowContributionsTest, TheCommandsOfAnExtensionAreInThePaletteByCategoryAndTitle) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto labels = palette_labels();
    EXPECT_TRUE(shows(labels, "Fixtures: Lazy Command"));
    EXPECT_TRUE(shows(labels, "Keyed"));
    EXPECT_FALSE(shows(labels, "anvil.contrib.lazy"));
    // A command that is contributed twice is listed once, with the first title.
    EXPECT_FALSE(shows(labels, "Keyed Again"));
}

TEST_F(MainWindowContributionsTest, RendersTheDisabledAndTheEnabledCommandsOfAnExtension) {
    create_window(true);
    if (!window_) {
        return;
    }
    window_->commands().execute("workbench.action.showCommands");
    QTest::keyClicks(window_->command_palette()->filter_field(), "ed");
    QApplication::processEvents();
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/palette_contributions.png");
    }
    EXPECT_GE(window_->command_palette()->shown_items().size(), 2U);
}

TEST_F(MainWindowContributionsTest, ARuleOfTheCommandPaletteHidesACommandUntilItsWhenHolds) {
    create_window(true);
    if (!window_) {
        return;
    }
    EXPECT_FALSE(shows(palette_labels(), "Hidden"));
    window_->command_palette()->cancel();

    window_->commands().execute("setContext", json::array({"contrib.showHidden", true}));
    EXPECT_TRUE(shows(palette_labels(), "Hidden"));
    window_->command_palette()->cancel();

    window_->commands().execute("setContext", json::array({"contrib.showHidden", nullptr}));
    EXPECT_FALSE(shows(palette_labels(), "Hidden"));
}

TEST_F(MainWindowContributionsTest, ChoosingACommandActivatesItsExtensionAndRunsIt) {
    create_window(true);
    if (!window_) {
        return;
    }
    window_->commands().execute("workbench.action.showCommands");
    ui::QuickPick* palette = window_->command_palette();
    QTest::keyClicks(palette->filter_field(), "Fixtures: Lazy");
    ASSERT_FALSE(palette->shown_items().empty());
    QTest::keyClick(palette->filter_field(), Qt::Key_Return);
    ASSERT_TRUE(wait_until([&] { return current_text() == "[lazy]"; })) << current_text();
}

TEST_F(MainWindowContributionsTest, ACommandWhoseEnablementIsFalseIsDisabledAndDoesNotRun) {
    create_window(true);
    if (!window_) {
        return;
    }
    window_->commands().execute("workbench.action.showCommands");
    ui::QuickPick* palette = window_->command_palette();
    QTest::keyClicks(palette->filter_field(), "Gated");
    ASSERT_FALSE(palette->shown_items().empty());
    QTest::keyClick(palette->filter_field(), Qt::Key_Return);
    EXPECT_TRUE(palette->isVisible());
    QTest::qWait(300);
    EXPECT_EQ(current_text(), "");
    palette->cancel();

    window_->view()->setFocus();
    window_->commands().execute("anvil.contrib.gated");
    QTest::keyClick(window_->view(), Qt::Key_7, Qt::ControlModifier | Qt::AltModifier);
    QTest::qWait(300);
    EXPECT_EQ(current_text(), "");

    window_->commands().execute("setContext", json::array({"contrib.armed", true}));
    window_->commands().execute("workbench.action.showCommands");
    QTest::keyClicks(window_->command_palette()->filter_field(), "Gated");
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Return);
    ASSERT_TRUE(wait_until([&] { return current_text() == "[gated]"; })) << current_text();
}

TEST_F(MainWindowContributionsTest, AnEnablementThatCannotBeReadDoesNotTakeTheCommandAway) {
    create_window(true);
    if (!window_) {
        return;
    }
    window_->commands().execute("workbench.action.showCommands");
    ui::QuickPick* palette = window_->command_palette();
    QTest::keyClicks(palette->filter_field(), "Typo");
    ASSERT_FALSE(palette->shown_items().empty());
    QTest::keyClick(palette->filter_field(), Qt::Key_Return);
    ASSERT_TRUE(wait_until([&] { return current_text() == "[typo]"; })) << current_text();
}

TEST_F(MainWindowContributionsTest, AKeyBindingOfTheExtensionRunsItsCommandWithThePlatformKey) {
    create_window(true);
    if (!window_) {
        return;
    }
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();

    QTest::keyClick(window_->view(), Qt::Key_9, Qt::ControlModifier | Qt::AltModifier);
    QTest::qWait(300);
    EXPECT_EQ(current_text(), "");

    QTest::keyClick(window_->view(), Qt::Key_8, Qt::ControlModifier | Qt::AltModifier);
    ASSERT_TRUE(wait_until([&] { return current_text() == "[keyed]"; })) << current_text();
}

TEST_F(MainWindowContributionsTest, AKeyBindingOfTheExtensionKeepsItsWhen) {
    create_window(true);
    if (!window_) {
        return;
    }
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->commands().execute("actions.find");
    ASSERT_TRUE(window_->find_bar()->find_field()->hasFocus());

    QTest::keyClick(window_->find_bar()->find_field(), Qt::Key_8,
                    Qt::ControlModifier | Qt::AltModifier);
    QTest::qWait(300);
    EXPECT_EQ(current_text(), "");
}

TEST_F(MainWindowContributionsTest, TheUsersBindingsWinOverThoseOfAnExtension) {
    keybindings_file_ =
        write("keybindings.json",
              R"j([{"key": "ctrl+alt+8", "command": "workbench.action.togglePanel"}])j");
    create_window(true);
    if (!window_) {
        return;
    }
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();

    QTest::keyClick(window_->view(), Qt::Key_8, Qt::ControlModifier | Qt::AltModifier);
    EXPECT_TRUE(window_->workbench()->is_visible(Part::panel));
    QTest::qWait(300);
    EXPECT_EQ(current_text(), "");
}

TEST_F(MainWindowTest, ThemesOfExtensionsAreListedAfterTheBuiltInOnesAndTheSettingSelectsOne) {
    extension_dirs_ = {ANVIL_THEMES_EXTENSION};
    settings_file_ = write("settings.json", R"j({"workbench.colorTheme": "Fixture Light"})j");
    create_window(true);
    if (!window_) {
        return;
    }
    const auto& themes = window_->themes().themes();
    ASSERT_EQ(themes.size(), 13U);
    EXPECT_EQ(themes[10].id, "Fixture Light");
    EXPECT_EQ(themes[10].kind, core::ThemeKind::light);
    EXPECT_EQ(themes[11].id, "fixture-included");
    EXPECT_EQ(themes[11].label, "Fixture Included");
    EXPECT_EQ(themes[11].kind, core::ThemeKind::dark);
    EXPECT_EQ(themes[12].id, "Fixture Missing");
    EXPECT_FALSE(themes[12].available);

    EXPECT_EQ(window_->themes().current(), "Fixture Light");
    EXPECT_EQ(window_->colors().color("editor.background"), QColor("#fdf6e3"));
}

TEST_F(MainWindowTest, AContributedThemeCanIncludeAFileAndAMissingOneFailsWithoutChangingTheTheme) {
    extension_dirs_ = {ANVIL_THEMES_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(window_->themes().select("Fixture Included"));
    EXPECT_EQ(window_->colors().color("editor.background"), QColor("#001122"));
    EXPECT_EQ(window_->colors().color("editor.foreground"), QColor("#123456"));
    EXPECT_FALSE(window_->themes().select("Fixture Missing"));
    EXPECT_EQ(window_->themes().current(), "fixture-included");
}

TEST_F(MainWindowContributionsTest,
       TheContributionsOfTheExtensionsAreReadAgainWhenTheHostRestarts) {
    const auto copy = scratch_ / "contributions";
    std::filesystem::copy(ANVIL_CONTRIBUTIONS_EXTENSION, copy,
                          std::filesystem::copy_options::recursive);
    extension_dirs_ = {copy};
    std::filesystem::create_directories(scratch_ / "project");
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(shows(palette_labels(), "Keyed"));
    window_->command_palette()->close();

    std::string manifest = *platform::read_file(copy / "package.json");
    const auto replace = [&](const std::string& from, const std::string& to) {
        const auto at = manifest.find(from);
        ASSERT_NE(at, std::string::npos) << from;
        manifest.replace(at, from.size(), to);
    };
    replace(R"("title": "Keyed")", R"("title": "Keyed Renamed")");
    replace(R"("linux": "ctrl+alt+8")", R"("linux": "ctrl+alt+6")");
    ASSERT_TRUE(platform::write_file(copy / "package.json", manifest).has_value());

    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    ASSERT_TRUE(wait_host_ready());

    const auto labels = palette_labels();
    EXPECT_TRUE(shows(labels, "Keyed Renamed"));
    EXPECT_FALSE(shows(labels, "Keyed"));
    window_->command_palette()->close();
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    new_untitled();
    window_->view()->setFocus();
    QTest::keyClick(window_->view(), Qt::Key_6, Qt::ControlModifier | Qt::AltModifier);
    ASSERT_TRUE(wait_until([&] { return current_text() == "[keyed]"; })) << current_text();
}

TEST_F(MainWindowContributionsTest, TheCommandsOfTheWindowAreSharedWithTheNewHost) {
    std::filesystem::create_directories(scratch_ / "project");
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    ASSERT_TRUE(wait_host_ready());

    std::optional<exthost::CallResult> result;
    window_->bridge().host()->commands().execute(
        "workbench.action.files.newUntitledFile", "[]",
        [&](exthost::CallResult r) { result = std::move(r); });
    ASSERT_TRUE(result.has_value());
    EXPECT_TRUE(result->has_value());
    EXPECT_EQ(window_->open_document_count(), 1U);
}

TEST_F(MainWindowTest, ThemesOfExtensionsAreListedOnceAfterARestart) {
    extension_dirs_ = {ANVIL_THEMES_EXTENSION};
    std::filesystem::create_directories(scratch_ / "project");
    create_window(true);
    if (!window_) {
        return;
    }
    const std::size_t count = window_->themes().themes().size();
    const std::string current = window_->themes().current();
    const auto theme_warnings = [&] {
        return std::ranges::count(logger_->entries(), "theme",
                                  &core::RecordingLogger::Entry::source);
    };
    const auto warnings = theme_warnings();

    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    ASSERT_TRUE(wait_host_ready());

    EXPECT_EQ(window_->themes().themes().size(), count);
    EXPECT_EQ(window_->themes().current(), current);
    EXPECT_EQ(theme_warnings(), warnings);
}

class PartPositionsTest : public MainWindowTest {
protected:
    void start_with(const std::string& settings) {
        settings_file_ = write("settings.json", settings);
        create_window();
        window_->resize(1000, 700);
        window_->show();
        QApplication::processEvents();
    }

    void add_container() {
        QPixmap pixmap(24, 24);
        pixmap.fill(Qt::black);
        ui::ViewContainer container;
        container.id = "workbench.view.explorer";
        container.title = "Explorer";
        container.icon = QIcon(pixmap);
        container.create = [] { return new QLabel("files"); };
        window_->view_containers().add(std::move(container));
        QApplication::processEvents();
    }

    std::string settings_text() const {
        return *platform::read_file(settings_file_);
    }
    QString title_of(const std::string& command) {
        QAction* action = menu_action(command);
        return action ? action->property("anvil.title").toString().remove(QLatin1Char('&'))
                      : QString();
    }
};

TEST_F(PartPositionsTest, TheStatusBarMenuItemShowsAndHidesTheStatusBarAndWritesTheSetting) {
    start_with("{}");
    QAction* item = menu_action("workbench.action.toggleStatusbarVisibility");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    EXPECT_TRUE(item->isChecked());
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::status_bar));

    item->trigger();
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::status_bar));
    EXPECT_NE(settings_text().find("\"workbench.statusBar.visible\": false"), std::string::npos);
    EXPECT_FALSE(menu_action("workbench.action.toggleStatusbarVisibility")->isChecked());

    menu_action("workbench.action.toggleStatusbarVisibility")->trigger();
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::status_bar));
    EXPECT_TRUE(menu_action("workbench.action.toggleStatusbarVisibility")->isChecked());
}

TEST_F(PartPositionsTest, TheWindowStartsWithThePartsWhereTheSettingsPutThem) {
    start_with(R"j({"workbench.statusBar.visible": false,
                    "workbench.sideBar.location": "right",
                    "workbench.activityBar.location": "hidden"})j");
    add_container();
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::status_bar));
    EXPECT_EQ(window_->workbench()->sidebar_side(), ui::Side::right);
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::activity_bar));
    EXPECT_TRUE(menu_action("workbench.action.activityBarLocation.hide")->isChecked());
    EXPECT_FALSE(menu_action("workbench.action.activityBarLocation.default")->isChecked());
}

TEST_F(PartPositionsTest, ASettingsFileEditedByHandMovesTheParts) {
    start_with("{}");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(settings_file_.string())));
    EXPECT_EQ(window_->workbench()->sidebar_side(), ui::Side::left);
    window_->change_setting("workbench.sideBar.location", "right");
    EXPECT_EQ(window_->workbench()->sidebar_side(), ui::Side::right);
    window_->change_setting("workbench.sideBar.location", "left");
    EXPECT_EQ(window_->workbench()->sidebar_side(), ui::Side::left);
}

TEST_F(PartPositionsTest, TheSideBarMenuItemNamesTheSideItMovesToAndMovesIt) {
    start_with("{}");
    add_container();
    window_->sidebar()->activate("workbench.view.explorer");
    QApplication::processEvents();
    EXPECT_EQ(title_of("workbench.action.toggleSidebarPosition"), "Move Primary Side Bar Right");

    menu_action("workbench.action.toggleSidebarPosition")->trigger();
    QApplication::processEvents();
    EXPECT_EQ(window_->workbench()->sidebar_side(), ui::Side::right);
    EXPECT_NE(settings_text().find("\"workbench.sideBar.location\": \"right\""), std::string::npos);
    EXPECT_EQ(title_of("workbench.action.toggleSidebarPosition"), "Move Primary Side Bar Left");
    const QWidget* sidebar = window_->workbench()->sidebar();
    const QWidget* activity = window_->workbench()->activity_bar();
    EXPECT_EQ(activity->mapTo(window_->workbench(), QPoint(activity->width(), 0)).x(),
              window_->workbench()->width());
    EXPECT_LT(sidebar->mapTo(window_->workbench(), QPoint(0, 0)).x(),
              activity->mapTo(window_->workbench(), QPoint(0, 0)).x());

    menu_action("workbench.action.toggleSidebarPosition")->trigger();
    EXPECT_EQ(window_->workbench()->sidebar_side(), ui::Side::left);
    EXPECT_EQ(title_of("workbench.action.toggleSidebarPosition"), "Move Primary Side Bar Right");
}

TEST_F(PartPositionsTest, TheActivityBarPositionItemsHideAndShowTheActivityBar) {
    start_with("{}");
    add_container();
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::activity_bar));
    EXPECT_TRUE(menu_action("workbench.action.activityBarLocation.default")->isChecked());
    EXPECT_FALSE(menu_action("workbench.action.activityBarLocation.hide")->isChecked());

    menu_action("workbench.action.activityBarLocation.hide")->trigger();
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::activity_bar));
    EXPECT_NE(settings_text().find("\"workbench.activityBar.location\": \"hidden\""),
              std::string::npos);
    EXPECT_TRUE(menu_action("workbench.action.activityBarLocation.hide")->isChecked());
    EXPECT_FALSE(menu_action("workbench.action.activityBarLocation.default")->isChecked());

    window_->sidebar()->activate("workbench.view.explorer");
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::sidebar));
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::activity_bar));

    menu_action("workbench.action.activityBarLocation.default")->trigger();
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::activity_bar));
    EXPECT_TRUE(menu_action("workbench.action.activityBarLocation.default")->isChecked());
}

TEST_F(PartPositionsTest, TheToggleCommandSwitchesTheActivityBarBetweenHiddenAndTheDefault) {
    start_with("{}");
    add_container();
    window_->commands().execute("workbench.action.toggleActivityBarVisibility");
    EXPECT_FALSE(window_->workbench()->is_visible(ui::Part::activity_bar));
    window_->commands().execute("workbench.action.toggleActivityBarVisibility");
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::activity_bar));
}

TEST_F(PartPositionsTest, TheTopAndBottomActivityBarItemsAreStillUnavailable) {
    start_with("{}");
    for (const char* id : {"workbench.action.activityBarLocation.top",
                           "workbench.action.activityBarLocation.bottom"}) {
        QAction* item = menu_action(id);
        ASSERT_NE(item, nullptr) << id;
        EXPECT_FALSE(item->isEnabled()) << id;
    }
}

TEST_F(PartPositionsTest, ThePanelPositionItemsMoveThePanelAndTheirCheckMarkFollows) {
    start_with("{}");
    window_->workbench()->set_visible(ui::Part::panel, true);
    QApplication::processEvents();

    struct Case {
        const char* id;
        ui::PanelPosition position;
    };
    const Case cases[] = {
        {"workbench.action.positionPanelTop", ui::PanelPosition::top},
        {"workbench.action.positionPanelLeft", ui::PanelPosition::left},
        {"workbench.action.positionPanelRight", ui::PanelPosition::right},
        {"workbench.action.positionPanelBottom", ui::PanelPosition::bottom},
    };
    EXPECT_TRUE(menu_action("workbench.action.positionPanelBottom")->isChecked());
    for (const Case& moved : cases) {
        QAction* item = menu_action(moved.id);
        ASSERT_NE(item, nullptr) << moved.id;
        EXPECT_TRUE(item->isEnabled()) << moved.id;
        item->trigger();
        QApplication::processEvents();
        EXPECT_EQ(window_->workbench()->panel_position(), moved.position) << moved.id;
        for (const Case& other : cases) {
            EXPECT_EQ(menu_action(other.id)->isChecked(), other.position == moved.position)
                << moved.id << " " << other.id;
        }
    }
}

TEST_F(PartPositionsTest, ThePanelCommandsPlaceThePanelAroundTheEditor) {
    start_with("{}");
    window_->workbench()->set_visible(ui::Part::panel, true);
    QApplication::processEvents();
    const auto panel = [&] { return window_->workbench()->panel(); };
    const auto editor = [&] { return window_->view(); };
    const auto origin = [&](const QWidget* widget) {
        return widget->mapTo(window_.get(), QPoint(0, 0));
    };

    window_->commands().execute("workbench.action.positionPanelTop");
    QApplication::processEvents();
    EXPECT_LT(origin(panel()).y(), origin(editor()).y());
    window_->commands().execute("workbench.action.positionPanelLeft");
    QApplication::processEvents();
    EXPECT_LT(origin(panel()).x(), origin(editor()).x());
    window_->commands().execute("workbench.action.positionPanelRight");
    QApplication::processEvents();
    EXPECT_GT(origin(panel()).x(), origin(editor()).x());
    window_->commands().execute("workbench.action.positionPanelBottom");
    QApplication::processEvents();
    EXPECT_GT(origin(panel()).y(), origin(editor()).y());
}

TEST_F(PartPositionsTest, MovingThePartsKeepsTheFocusInTheEditor) {
    start_with("{}");
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    window_->workbench()->set_visible(ui::Part::panel, true);
    window_->workbench()->set_visible(ui::Part::sidebar, true);
    window_->view()->setFocus();
    ASSERT_TRUE(window_->view()->hasFocus());

    window_->commands().execute("workbench.action.toggleSidebarPosition");
    EXPECT_TRUE(window_->view()->hasFocus());
    window_->commands().execute("workbench.action.positionPanelLeft");
    EXPECT_TRUE(window_->view()->hasFocus());
    type("x");
    EXPECT_EQ(current_text(), "x");
}

TEST_F(PartPositionsTest, TheSideBarButtonOfTheTitleBarShowsTheSideTheSideBarIsOn) {
    custom_title_bar_ = true;
    start_with("{}");
    ASSERT_NE(window_->title_bar(), nullptr);
    ASSERT_TRUE(window_->title_bar()->sidebar_button()->isVisible());
    const auto icon_pixels = [&] {
        return window_->title_bar()->sidebar_button()->grab().toImage();
    };
    for (const bool shown : {false, true}) {
        window_->workbench()->set_visible(ui::Part::sidebar, shown);
        QApplication::processEvents();
        const QImage left = icon_pixels();
        window_->commands().execute("workbench.action.toggleSidebarPosition");
        QApplication::processEvents();
        EXPECT_NE(icon_pixels(), left) << shown;
        window_->commands().execute("workbench.action.toggleSidebarPosition");
        QApplication::processEvents();
        EXPECT_EQ(icon_pixels(), left) << shown;
    }
}

TEST_F(PartPositionsTest, RendersTheWindowWithTheSideBarAndThePanelOnTheRight) {
    start_with(R"j({"workbench.sideBar.location": "right"})j");
    ASSERT_TRUE(window_->open_file(
        QString::fromStdString(write("sample.txt", "hello, world\nsecond line\n").string())));
    add_container();
    window_->sidebar()->activate("workbench.view.explorer");
    window_->workbench()->set_visible(ui::Part::panel, true);
    window_->commands().execute("workbench.action.positionPanelRight");
    QApplication::processEvents();
    const QImage image = window_->grab().toImage();
    EXPECT_GT(image.width(), 100);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/main_window_parts_on_the_right.png");
    }
}

class LanguageTest : public MainWindowTest {
protected:
    void SetUp() override {
        MainWindowTest::SetUp();
        extension_dirs_ = {ANVIL_DOCUMENTS_EXTENSION, ANVIL_LANGUAGES_EXTENSION};
    }

    // What the status bar shows for the language of the shown document.
    QString shown_language() const {
        const auto* item = window_->status_bar().item("status.editor.language");
        return item ? item->text : QString("(none)");
    }

    // The language id that extensions see for the active editor.
    std::string host_language() {
        return run("anvil.docs.active")["languageId"].get<std::string>();
    }

    bool open(const std::filesystem::path& path) {
        return window_->open_file(QString::fromStdString(path.string()));
    }

    // Waits for the language that extensions see to be `id`.
    bool host_language_becomes(const std::string& id) {
        return wait_until([&] { return host_language() == id; });
    }
};

TEST_F(LanguageTest, DocumentsHaveTheLanguageOfTheirFileForTheWindowAndForExtensions) {
    create_window(true);
    if (!window_) {
        return;
    }
    struct Case {
        const char* name;
        const char* content;
        const char* id;
        const char* shown;
    };
    const Case cases[] = {
        {"a.fixture", "", "fixturelang", "Fixture Language"},
        {"fixturefile", "", "fixturelang", "Fixture Language"},
        {"fixture-x.cfg", "", "fixturelang", "Fixture Language"},
        {"a.ts", "", "typescript", "TypeScript"},
        {"b.unknown", "", "plaintext", "Plain Text"},
        {"notes.txt", "", "plaintext", "Plain Text"},
        {"fixturescript", "#!fixture\nx", "fixturelang", "Fixture Language"},
        {"pyscript", "#!/usr/bin/env python3\nx", "python", "Python"},
        {"later", "x\n#!/usr/bin/env python3", "plaintext", "Plain Text"},
    };
    for (const Case& c : cases) {
        ASSERT_TRUE(open(write(c.name, c.content))) << c.name;
        EXPECT_EQ(host_language(), c.id) << c.name;
        EXPECT_EQ(shown_language(), c.shown) << c.name;
    }
}

TEST_F(LanguageTest, TheBuiltInLanguagesHaveTheirCommentTokens) {
    create_window();
    const auto python = window_->language_comments("python");
    ASSERT_TRUE(python.has_value());
    EXPECT_EQ(python->line, "#");
    EXPECT_EQ(python->block, (core::BlockComment{"\"\"\"", "\"\"\""}));
    const auto html = window_->language_comments("html");
    ASSERT_TRUE(html.has_value());
    EXPECT_FALSE(html->line);
    EXPECT_EQ(html->block, (core::BlockComment{"<!--", "-->"}));
    const auto cpp = window_->language_comments("cpp");
    ASSERT_TRUE(cpp.has_value());
    EXPECT_EQ(cpp->line, "//");
    EXPECT_FALSE(window_->language_comments("plaintext").has_value());
    EXPECT_FALSE(window_->language_comments("no-such-language").has_value());
    EXPECT_FALSE(window_->language_comments("").has_value());
}

TEST_F(LanguageTest, ALanguageConfigurationOfAnExtensionGivesItsLanguageTokensAndOverlaysTheirs) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto fixture = window_->language_comments("fixturelang");
    ASSERT_TRUE(fixture.has_value());
    EXPECT_EQ(fixture->line, "%%");
    EXPECT_FALSE(fixture->line_no_indent);
    EXPECT_EQ(fixture->block, (core::BlockComment{"<%", "%>"}));

    // The extension sets only a block comment for Python, which replaces the built-in one and
    // leaves the line token.
    const auto python = window_->language_comments("python");
    ASSERT_TRUE(python.has_value());
    EXPECT_EQ(python->line, "#");
    EXPECT_EQ(python->block, (core::BlockComment{"'''", "'''"}));

    EXPECT_EQ(window_->language_comments("cpp")->block, (core::BlockComment{"/*", "*/"}));
}

TEST_F(LanguageTest, AConfigurationThatCannotBeReadOrHasNoCommentsGivesNoTokensAndIsLoggedOnce) {
    create_window(true);
    if (!window_) {
        return;
    }
    for (const char* id : {"fixturebad", "fixturemissing", "fixtureempty"}) {
        EXPECT_FALSE(window_->language_comments(id).has_value()) << id;
    }
    const auto logged = [&](std::string_view file) {
        return std::ranges::count_if(logger_->entries(), [&](const auto& entry) {
            return entry.message.find(file) != std::string::npos;
        });
    };
    EXPECT_EQ(logged("bad-configuration.json"), 1);
    EXPECT_EQ(logged("missing-configuration.json"), 1);
    EXPECT_EQ(logged("empty-configuration.json"), 0);
    // A restart of the extension host reads the same files again and does not log them again.
    const auto folder = scratch_ / "folder";
    std::filesystem::create_directories(folder);
    ASSERT_TRUE(window_->open_folder(folder));
    EXPECT_EQ(logged("bad-configuration.json"), 1);
    EXPECT_EQ(logged("missing-configuration.json"), 1);
    EXPECT_TRUE(window_->language_comments("fixturelang").has_value());
}

TEST_F(LanguageTest, TheFirstLineOfEachDocumentIsTheOneThatIsRead) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("first", "#!/usr/bin/env python3\n")));
    ASSERT_TRUE(open(write("second", "plain\n")));
    EXPECT_EQ(host_language(), "plaintext");
    ASSERT_TRUE(open(write("first", "#!/usr/bin/env python3\n")));
    EXPECT_EQ(host_language(), "python");
}

TEST_F(LanguageTest, SavingAsAnotherNameChangesTheLanguageEverywhere) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.txt", "abc")));
    ASSERT_EQ(host_language(), "plaintext");
    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "b.fixture").string())));
    EXPECT_EQ(host_language(), "fixturelang");
    EXPECT_EQ(shown_language(), "Fixture Language");
    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "c.ts").string())));
    EXPECT_EQ(host_language(), "typescript");
    EXPECT_EQ(shown_language(), "TypeScript");
}

TEST_F(LanguageTest, AnAssociationOfTheUserOverridesTheExtensionsAndUpdatesOpenDocuments) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.fixture", "abc")));
    ASSERT_TRUE(open(write("b.txt", "abc")));
    EXPECT_EQ(shown_language(), "Plain Text");

    window_->change_setting("files.associations",
                            json{{"*.fixture", "markdown"}, {"*.txt", "python"}});
    EXPECT_TRUE(host_language_becomes("python"));
    EXPECT_EQ(shown_language(), "Python");
    ASSERT_TRUE(open(write("a.fixture", "abc")));
    EXPECT_EQ(host_language(), "markdown");
    EXPECT_EQ(shown_language(), "Markdown");

    window_->change_setting("files.associations", json::object());
    EXPECT_TRUE(host_language_becomes("fixturelang"));
    EXPECT_EQ(shown_language(), "Fixture Language");
    ASSERT_TRUE(open(write("b.txt", "abc")));
    EXPECT_EQ(host_language(), "plaintext");
}

TEST_F(LanguageTest, AnAssociationOfALanguageThatDoesNotExistGivesPlainText) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.fixture", "abc")));
    window_->change_setting("files.associations", json{{"*.fixture", "nosuchlanguage"}});
    EXPECT_TRUE(host_language_becomes("plaintext"));
    EXPECT_EQ(shown_language(), "Plain Text");
}

TEST_F(LanguageTest, AnEntryOfTheAssociationsThatIsNotALanguageIdIsLoggedAndTheOthersApply) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.txt", "abc")));
    window_->change_setting("files.associations", json{{"*.txt", "python"}, {"*.bad", 3}});
    EXPECT_TRUE(host_language_becomes("python"));
    EXPECT_TRUE(std::ranges::any_of(logger_->entries(), [](const auto& entry) {
        return entry.message.find("*.bad") != std::string::npos;
    }));
}

TEST_F(LanguageTest, ADocumentThatAnExtensionCreatesWithALanguageKeepsIt) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.txt", "abc")));
    ASSERT_TRUE(window_->close_document(0));
    const json created = run("anvil.docs.create", json::array({"python", "x = 1"}));
    ASSERT_EQ(created["languageId"], "python");
    ASSERT_TRUE(wait_until([&] { return shown_language() == "Python"; }));

    window_->change_setting("files.associations", json{{"*.txt", "markdown"}});
    ASSERT_TRUE(open(write("a.txt", "abc")));
    EXPECT_TRUE(host_language_becomes("markdown"));
    ASSERT_TRUE(window_->close_document(0));
    EXPECT_EQ(host_language(), "python");
    EXPECT_EQ(shown_language(), "Python");
}

TEST_F(LanguageTest, TheLanguageOfTheShownDocumentIsInTheStatusBarWithoutAnExtensionHost) {
    create_window();
    EXPECT_EQ(shown_language(), "Plain Text");
    ASSERT_TRUE(open(write("a.ts", "abc")));
    EXPECT_EQ(shown_language(), "TypeScript");
    window_->change_setting("files.associations", json{{"*.ts", "python"}});
    EXPECT_EQ(shown_language(), "Python");
    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "b.md").string())));
    EXPECT_EQ(shown_language(), "Markdown");
}

class NavigationHistoryTest : public MainWindowTest {
protected:
    static std::string numbered_lines(int count) {
        std::string text;
        for (int i = 0; i < count; ++i) {
            text += "line " + std::to_string(i) + "\n";
        }
        return text;
    }

    void open(const std::filesystem::path& path) {
        ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    }

    std::size_t offset_of_line(std::size_t line) const {
        return window_->current_document()->text().offset_at({line, 0});
    }
    void go_to_line(std::size_t line) {
        window_->view()->select_range(core::Selection::caret(offset_of_line(line)));
    }
    std::size_t caret_line() const {
        const core::Document& document = *window_->current_document();
        return document.text().position_at(document.selections().primary().active).line;
    }
    std::string shown_name() const {
        return window_->current_uri().file_path()->filename().string();
    }
    bool close_tab_of(const core::Uri& uri) {
        const auto& tabs = window_->editor_layout().group(window_->editor_layout().focused())->tabs;
        const auto at = std::ranges::find(tabs, uri);
        return at != tabs.end() &&
               window_->close_document(static_cast<std::size_t>(at - tabs.begin()));
    }
    bool enabled(const char* command) {
        QAction* item = menu_action(command);
        return item && item->isEnabled();
    }
    void run(const char* command) {
        QAction* item = menu_action(command);
        ASSERT_NE(item, nullptr) << command;
        ASSERT_TRUE(item->isEnabled()) << command;
        item->trigger();
    }
};

TEST_F(NavigationHistoryTest, TheGoMenuItemsAreDisabledUntilThereIsAPlaceToGoTo) {
    create_window();
    for (const char* command : {"workbench.action.navigateBack", "workbench.action.navigateForward",
                                "workbench.action.navigateToLastEditLocation"}) {
        QAction* item = menu_action(command);
        ASSERT_NE(item, nullptr) << command;
        EXPECT_FALSE(item->isEnabled()) << command;
    }
}

TEST_F(NavigationHistoryTest, BackAndForwardReturnToTheLinesTheCaretWasLeftOn) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    go_to_line(80);
    go_to_line(150);
    ASSERT_EQ(caret_line(), 150U);

    run("workbench.action.navigateBack");
    EXPECT_EQ(shown_name(), "a.txt");
    EXPECT_EQ(caret_line(), 80U);
    run("workbench.action.navigateBack");
    EXPECT_EQ(caret_line(), 0U);
    EXPECT_TRUE(enabled("workbench.action.navigateBack"));

    run("workbench.action.navigateForward");
    EXPECT_EQ(caret_line(), 80U);
    run("workbench.action.navigateForward");
    EXPECT_EQ(caret_line(), 150U);
    EXPECT_FALSE(enabled("workbench.action.navigateForward"));
}

TEST_F(NavigationHistoryTest, SmallMovesInTheSameAreaAddNoPlace) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    const std::size_t before = window_->navigation_history().selections().entries().size();
    for (const std::size_t line : {3U, 7U, 12U, 5U, 9U}) {
        go_to_line(line);
    }
    EXPECT_EQ(window_->navigation_history().selections().entries().size(), before);
    go_to_line(60);
    EXPECT_EQ(window_->navigation_history().selections().entries().size(), before + 1);
}

TEST_F(NavigationHistoryTest, WalkingTheHistoryAddsNoPlaces) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    go_to_line(80);
    open(write("b.txt", numbered_lines(200)));
    go_to_line(120);
    const auto before = window_->navigation_history().selections().entries();

    for (int round = 0; round < 2; ++round) {
        while (enabled("workbench.action.navigateBack")) {
            run("workbench.action.navigateBack");
        }
        while (enabled("workbench.action.navigateForward")) {
            run("workbench.action.navigateForward");
        }
    }
    EXPECT_EQ(window_->navigation_history().selections().entries(), before);
    EXPECT_EQ(shown_name(), "b.txt");
    EXPECT_EQ(caret_line(), 120U);
}

TEST_F(NavigationHistoryTest, BackSwitchesDocumentsAndForwardComesBack) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    go_to_line(40);
    open(write("b.txt", numbered_lines(200)));
    go_to_line(90);

    run("workbench.action.navigateBack");
    EXPECT_EQ(shown_name(), "b.txt");
    EXPECT_EQ(caret_line(), 0U);
    run("workbench.action.navigateBack");
    EXPECT_EQ(shown_name(), "a.txt");
    EXPECT_EQ(caret_line(), 40U);
    run("workbench.action.navigateForward");
    EXPECT_EQ(shown_name(), "b.txt");
}

TEST_F(NavigationHistoryTest, ADocumentThatWasClosedIsOpenedAgain) {
    create_window();
    const auto a = write("a.txt", numbered_lines(200));
    open(a);
    go_to_line(70);
    open(write("b.txt", numbered_lines(10)));
    ASSERT_TRUE(close_tab_of(core::Uri::file(a)));
    ASSERT_TRUE(window_->editor_layout().locations(core::Uri::file(a)).empty());

    run("workbench.action.navigateBack");
    EXPECT_EQ(shown_name(), "a.txt");
    EXPECT_EQ(caret_line(), 70U);
}

TEST_F(NavigationHistoryTest, ADeletedFileIsForgottenAndTheWindowStaysWhereItIs) {
    create_window();
    const auto a = write("a.txt", numbered_lines(200));
    open(a);
    go_to_line(70);
    open(write("b.txt", numbered_lines(10)));
    ASSERT_TRUE(close_tab_of(core::Uri::file(a)));
    std::filesystem::remove(a);

    run("workbench.action.navigateBack");
    EXPECT_EQ(shown_name(), "b.txt");
    for (const auto& entry : window_->navigation_history().selections().entries()) {
        EXPECT_NE(entry.uri, core::Uri::file(a));
    }
}

TEST_F(NavigationHistoryTest, AClosedUntitledDocumentLeavesNoPlaces) {
    create_window();
    window_->commands().execute("workbench.action.files.newUntitledFile");
    const core::Uri untitled = window_->current_uri();
    ASSERT_FALSE(untitled.file_path());
    open(write("a.txt", numbered_lines(10)));
    ASSERT_TRUE(close_tab_of(untitled));
    for (const auto& entry : window_->navigation_history().selections().entries()) {
        EXPECT_NE(entry.uri, untitled);
    }
}

TEST_F(NavigationHistoryTest, ThePlacesOfAClosedGroupAreForgotten) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    go_to_line(60);
    window_->commands().execute("workbench.action.splitEditorRight");
    const workbench::GroupId second = window_->editor_layout().focused();
    open(write("b.txt", numbered_lines(200)));
    go_to_line(90);
    window_->editor_layout().focus(second);
    window_->commands().execute("workbench.action.closeGroup");
    ASSERT_EQ(window_->editor_layout().group_ids().size(), 1U);
    for (const auto& entry : window_->navigation_history().selections().entries()) {
        EXPECT_NE(entry.group, second);
    }
}

TEST_F(NavigationHistoryTest, BackShowsADocumentInTheGroupThatHadIt) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    go_to_line(60);
    const workbench::GroupId first = window_->editor_layout().focused();
    window_->commands().execute("workbench.action.splitEditorRight");
    const workbench::GroupId second = window_->editor_layout().focused();
    ASSERT_NE(first, second);
    open(write("b.txt", numbered_lines(200)));

    while (enabled("workbench.action.navigateBack") &&
           window_->editor_layout().focused() != first) {
        run("workbench.action.navigateBack");
    }
    EXPECT_EQ(window_->editor_layout().focused(), first);
    EXPECT_EQ(shown_name(), "a.txt");
}

TEST_F(NavigationHistoryTest, ATabDroppedOnAnotherGroupTakesItsPlacesAlong) {
    create_window();
    const auto a = write("a.txt", numbered_lines(200));
    open(a);
    go_to_line(60);
    const workbench::GroupId first = window_->editor_layout().focused();
    window_->commands().execute("workbench.action.splitEditorRight");
    const workbench::GroupId second = window_->editor_layout().focused();
    window_->editor_layout().focus(first);
    const int index = static_cast<int>(*window_->editor_layout().group(first)->active);

    emit window_->editor_area()->tab_dropped_on_group(first, index, second);
    for (const auto& entry : window_->navigation_history().selections().entries()) {
        if (entry.uri == core::Uri::file(a)) {
            EXPECT_EQ(entry.group, second);
        }
    }
    EXPECT_EQ(window_->editor_layout().group(second)->tabs.back(), core::Uri::file(a));
}

TEST_F(NavigationHistoryTest, LastEditLocationGoesToTheNewestEditAndBackReturns) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    go_to_line(70);
    type("X");
    open(write("b.txt", numbered_lines(200)));
    go_to_line(30);
    ASSERT_EQ(shown_name(), "b.txt");

    run("workbench.action.navigateToLastEditLocation");
    EXPECT_EQ(shown_name(), "a.txt");
    EXPECT_EQ(caret_line(), 70U);
    run("workbench.action.navigateBack");
    EXPECT_EQ(shown_name(), "b.txt");
    EXPECT_EQ(caret_line(), 30U);
}

TEST_F(NavigationHistoryTest, OnlyEditsMakeAnEditLocation) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    go_to_line(70);
    EXPECT_FALSE(enabled("workbench.action.navigateToLastEditLocation"));
    type("X");
    EXPECT_TRUE(enabled("workbench.action.navigateToLastEditLocation"));
}

TEST_F(NavigationHistoryTest, TheGoMenuItemsRunTheirCommands) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    go_to_line(80);
    type("x");
    run("workbench.action.navigateBack");
    const std::vector<std::string> ids = {"workbench.action.navigateBack",
                                          "workbench.action.navigateForward",
                                          "workbench.action.navigateToLastEditLocation"};
    std::vector<std::string> executed;
    for (const std::string& id : ids) {
        window_->commands().add(id, "recorded",
                                [&executed, id](const json&) { executed.push_back(id); });
    }
    for (const std::string& id : ids) {
        QAction* item = menu_action(id);
        ASSERT_NE(item, nullptr) << id;
        ASSERT_TRUE(item->isEnabled()) << id;
        executed.clear();
        item->trigger();
        EXPECT_EQ(executed, std::vector<std::string>{id}) << id;
    }
}

TEST_F(NavigationHistoryTest, AFileThatCannotBeReadAnymoreIsForgottenAfterTheWarning) {
    create_window();
    const auto a = write("a.txt", numbered_lines(200));
    open(a);
    go_to_line(70);
    open(write("b.txt", numbered_lines(10)));
    ASSERT_TRUE(close_tab_of(core::Uri::file(a)));
    write("a.txt", "\xff\xfe\xfd");

    answer_next_prompt(QMessageBox::Ok);
    run("workbench.action.navigateBack");
    EXPECT_TRUE(prompt_shown_);
    EXPECT_EQ(shown_name(), "b.txt");
    for (const auto& entry : window_->navigation_history().selections().entries()) {
        EXPECT_NE(entry.uri, core::Uri::file(a));
    }
}

TEST_F(NavigationHistoryTest, APlaceBeyondTheEndOfAShortenedDocumentIsClampedAndAddsNoPlace) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    go_to_line(150);
    go_to_line(20);
    const core::Document& document = *window_->current_document();
    const std::vector<core::Edit> cut = {{offset_of_line(100), document.text().size(), ""}};
    ASSERT_TRUE(window_->current_document()->apply_edits(cut).has_value());
    const auto before = window_->navigation_history().selections().entries();

    run("workbench.action.navigateBack");
    EXPECT_EQ(window_->navigation_history().selections().entries(), before);
    EXPECT_GE(caret_line(), 99U);
    EXPECT_TRUE(enabled("workbench.action.navigateForward"));
}

TEST_F(NavigationHistoryTest, AMoveNearAPlaceReachedByWalkingReplacesItAndKeepsTheRest) {
    create_window();
    open(write("a.txt", numbered_lines(200)));
    go_to_line(80);
    go_to_line(150);
    const std::size_t count = window_->navigation_history().selections().entries().size();

    run("workbench.action.navigateBack");
    ASSERT_EQ(caret_line(), 80U);
    go_to_line(84);
    EXPECT_EQ(window_->navigation_history().selections().entries().size(), count);
    EXPECT_EQ(window_->navigation_history().selections().current()->selection.line(), 84U);
    EXPECT_TRUE(enabled("workbench.action.navigateForward"));
}

TEST_F(NavigationHistoryTest, ASavedUntitledDocumentKeepsItsPlacesInTheOrderTheyWereVisited) {
    create_window();
    window_->commands().execute("workbench.action.files.newUntitledFile");
    const core::Uri untitled = window_->current_uri();
    type("hello");
    open(write("a.txt", numbered_lines(10)));
    window_->editor_layout().show(untitled);
    ASSERT_EQ(window_->current_uri(), untitled);
    const core::Uri saved = core::Uri::file(scratch_ / "saved.txt");
    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "saved.txt").string())));

    const auto& entries = window_->navigation_history().selections().entries();
    EXPECT_EQ(std::ranges::count(entries, saved, &workbench::NavigationEntry::uri), 2);
    EXPECT_EQ(std::ranges::count(entries, untitled, &workbench::NavigationEntry::uri), 0);
}

TEST_F(NavigationHistoryTest, TheMenuShowsTheKeysOfTheCommands) {
    create_window();
    QAction* last = menu_action("workbench.action.navigateToLastEditLocation");
    ASSERT_NE(last, nullptr);
    EXPECT_TRUE(last->text().endsWith("\tCtrl+K Ctrl+Q")) << last->text().toStdString();
}

class ChangeLanguageModeTest : public LanguageTest {
protected:
    static constexpr const char* command = "workbench.action.editor.changeLanguageMode";

    // The labels of the items of the pick that the command opened.
    std::vector<QString> labels() const {
        std::vector<QString> result;
        for (const ui::QuickPickItem& item : window_->command_palette()->items()) {
            result.push_back(item.label);
        }
        return result;
    }

    // Types `text` in the open pick and chooses the item that matches best.
    void choose(const QString& text) {
        ui::QuickPick* pick = window_->command_palette();
        ASSERT_TRUE(pick->isVisible());
        QTest::keyClicks(pick->filter_field(), text);
        QTest::keyClick(pick->filter_field(), Qt::Key_Return);
        QApplication::processEvents();
    }
};

TEST_F(ChangeLanguageModeTest, ListsTheEntriesThenTheLanguagesByNameWithTheCurrentOneMarked) {
    create_window();
    ASSERT_TRUE(open(write("a.ts", "abc")));
    window_->commands().execute(command);
    ui::QuickPick* pick = window_->command_palette();
    ASSERT_TRUE(pick->isVisible());

    const auto& items = pick->items();
    ASSERT_GT(items.size(), 70U);
    EXPECT_EQ(items[0].label, "Auto Detect");
    EXPECT_EQ(items[1].label, "Configure File Association for '.ts'…");
    EXPECT_TRUE(items[2].separator);
    EXPECT_EQ(items[2].label, "languages (identifier)");
    for (std::size_t i = 0; i < 2; ++i) {
        EXPECT_FALSE(items[i].separator);
        EXPECT_TRUE(items[i].description.isEmpty());
    }
    for (std::size_t i = 3; i < items.size(); ++i) {
        const ui::QuickPickItem& item = items[i];
        EXPECT_FALSE(item.separator) << item.label.toStdString();
        EXPECT_TRUE(item.detail.isEmpty()) << item.label.toStdString();
        EXPECT_TRUE(item.description.startsWith("(") && item.description.contains(")"))
            << item.label.toStdString();
        if (i > 3) {
            EXPECT_LE(items[i - 1].label.compare(item.label, Qt::CaseInsensitive), 0)
                << item.label.toStdString();
        }
        EXPECT_EQ(item.description.endsWith("Configured Language"), item.label == "TypeScript")
            << item.label.toStdString();
    }
    const auto typescript =
        std::ranges::find(items, QString("TypeScript"), &ui::QuickPickItem::label);
    ASSERT_NE(typescript, items.end());
    EXPECT_EQ(typescript->description, "(typescript) - Configured Language");
    const auto plain = std::ranges::find(items, QString("Plain Text"), &ui::QuickPickItem::label);
    ASSERT_NE(plain, items.end());
    EXPECT_EQ(plain->description, "(plaintext)");
    EXPECT_EQ(pick->filter_field()->text(), "");
}

TEST_F(ChangeLanguageModeTest, EachLanguageHasItsSetiIconAndTheEntriesAboveHaveNone) {
    create_window();
    ASSERT_TRUE(open(write("a.ts", "abc")));
    window_->commands().execute(command);
    ui::QuickPick* pick = window_->command_palette();
    const auto& items = pick->items();
    ASSERT_GT(items.size(), 70U);
    for (std::size_t i = 0; i < 3; ++i) {
        EXPECT_FALSE(items[i].icon) << i;
    }
    std::size_t with_their_own = 0;
    for (std::size_t i = 3; i < items.size(); ++i) {
        const ui::QuickPickItem& item = items[i];
        const std::string id = item.description.section('(', 1).section(')', 0, 0).toStdString();
        const ui::SetiIcon icon = ui::seti_icon(id);
        ASSERT_TRUE(item.icon) << id;
        EXPECT_EQ(item.icon->font_family, ui::seti_font_family()) << id;
        EXPECT_EQ(item.icon->dark.code, icon.dark.code) << id;
        EXPECT_EQ(item.icon->dark.color, QColor::fromRgba(icon.dark.color)) << id;
        EXPECT_EQ(item.icon->light.code, icon.light.code) << id;
        EXPECT_EQ(item.icon->light.color, QColor::fromRgba(icon.light.color)) << id;
        with_their_own += icon != ui::seti_default_icon() ? 1 : 0;
    }
    EXPECT_GT(with_their_own, 50U);

    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->resize(900, 640);
        QApplication::processEvents();
        window_->grab().save(QString::fromUtf8(directory) + "/language_icons_dark.png");
        QTest::keyClick(pick->filter_field(), Qt::Key_Escape);
        window_->commands().execute("workbench.action.selectTheme");
        QTest::keyClicks(pick->filter_field(), "Light 2026");
        QTest::keyClick(pick->filter_field(), Qt::Key_Return);
        QApplication::processEvents();
        window_->commands().execute(command);
        QApplication::processEvents();
        window_->grab().save(QString::fromUtf8(directory) + "/language_icons_light.png");
    }
}

TEST_F(ChangeLanguageModeTest,
       AnEmptyDocumentHasNoAutoDetectAndADocumentWithoutAFileNoAssociation) {
    create_window();
    window_->commands().execute(command);
    const auto& items = window_->command_palette()->items();
    ASSERT_GT(items.size(), 70U);
    EXPECT_TRUE(items[0].separator) << "no Auto Detect for an empty document, no association";
    const auto plain = std::ranges::find(items, QString("Plain Text"), &ui::QuickPickItem::label);
    ASSERT_NE(plain, items.end());
    EXPECT_EQ(plain->description, "(plaintext) - Configured Language");
    const auto starts_with_configure = [&] {
        return std::ranges::any_of(
            labels(), [](const QString& label) { return label.startsWith("Configure"); });
    };
    EXPECT_FALSE(starts_with_configure());

    type("x");
    window_->command_palette()->cancel();
    window_->commands().execute(command);
    EXPECT_EQ(window_->command_palette()->items()[0].label, "Auto Detect");
    EXPECT_FALSE(starts_with_configure()) << "an untitled document has no file extension";
    ASSERT_TRUE(open(write("Makefile", "all:")));
    window_->command_palette()->cancel();
    window_->commands().execute(command);
    EXPECT_FALSE(starts_with_configure()) << "a file without an extension";
}

TEST_F(ChangeLanguageModeTest, AutoDetectGivesUpAPickedLanguageAndTheFileDecidesAgain) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.ts", "abc")));
    window_->commands().execute(command);
    choose("Python");
    ASSERT_TRUE(host_language_becomes("python"));

    window_->commands().execute(command);
    choose("Auto Detect");
    EXPECT_TRUE(host_language_becomes("typescript"));
    EXPECT_EQ(shown_language(), "TypeScript");

    // It follows the associations again.
    window_->change_setting("files.associations", json{{"*.ts", "markdown"}});
    EXPECT_TRUE(host_language_becomes("markdown"));
    EXPECT_EQ(shown_language(), "Markdown");
}

TEST_F(ChangeLanguageModeTest, APickedLanguageThatSurvivedSaveAsIsGivenUpByAutoDetectToo) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.txt", "abc")));
    window_->commands().execute(command);
    choose("Python");
    ASSERT_TRUE(host_language_becomes("python"));
    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "b.ts").string())));
    ASSERT_EQ(host_language(), "python");

    window_->commands().execute(command);
    choose("Auto Detect");
    EXPECT_TRUE(host_language_becomes("typescript"));
    window_->change_setting("files.associations", json{{"*.ts", "markdown"}});
    EXPECT_TRUE(host_language_becomes("markdown"));
}

TEST_F(ChangeLanguageModeTest, AutoDetectReadsTheFirstLineOfAFileWithoutAKnownName) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("script", "#!/usr/bin/env python3\nx")));
    ASSERT_EQ(host_language(), "python");
    window_->commands().execute(command);
    choose("Markdown");
    ASSERT_TRUE(host_language_becomes("markdown"));
    window_->commands().execute(command);
    choose("Auto Detect");
    EXPECT_TRUE(host_language_becomes("python"));
}

TEST_F(ChangeLanguageModeTest, ChoosingALanguageChangesItForExtensionsAndTheStatusBar) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.ts", "abc")));
    ASSERT_EQ(host_language(), "typescript");
    window_->commands().execute(command);
    choose("Python");
    EXPECT_TRUE(window_->command_palette()->isHidden());
    EXPECT_TRUE(host_language_becomes("python"));
    EXPECT_EQ(shown_language(), "Python");

    window_->commands().execute(command);
    const auto& items = window_->command_palette()->items();
    const auto python = std::ranges::find(items, QString("Python"), &ui::QuickPickItem::label);
    ASSERT_NE(python, items.end());
    EXPECT_EQ(python->description, "(python) - Configured Language");
}

TEST_F(ChangeLanguageModeTest, CancellingChangesNothing) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.ts", "abc")));
    window_->commands().execute(command);
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Escape);
    EXPECT_TRUE(window_->command_palette()->isHidden());
    EXPECT_EQ(host_language(), "typescript");
    EXPECT_EQ(shown_language(), "TypeScript");
    // The next use of the palette is the command palette again.
    window_->commands().execute("workbench.action.showCommands");
    EXPECT_EQ(window_->command_palette()->filter_field()->text(), ">");
    EXPECT_NE(window_->command_palette()->items().front().label, "TypeScript");
}

TEST_F(ChangeLanguageModeTest,
       TheChoiceSurvivesSaveAsAndAChangeOfTheAssociationsAndEndsWithTheDocument) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.txt", "abc")));
    window_->commands().execute(command);
    choose("Python");
    ASSERT_TRUE(host_language_becomes("python"));

    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "b.ts").string())));
    EXPECT_EQ(host_language(), "python");
    EXPECT_EQ(shown_language(), "Python");

    window_->change_setting("files.associations", json{{"*.ts", "markdown"}});
    ASSERT_TRUE(open(write("c.ts", "abc")));
    EXPECT_TRUE(host_language_becomes("markdown"));
    ASSERT_TRUE(open(scratch_ / "b.ts"));
    EXPECT_EQ(host_language(), "python");
    EXPECT_EQ(shown_language(), "Python");

    ASSERT_TRUE(window_->close_document(1));
    ASSERT_TRUE(open(scratch_ / "b.ts"));
    EXPECT_EQ(host_language(), "markdown");
    EXPECT_EQ(shown_language(), "Markdown");
}

TEST_F(ChangeLanguageModeTest, TheChoiceGoesWithTheDocumentThatAChangeOfFolderCloses) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto file = write("a.ts", "abc");
    ASSERT_TRUE(open(file));
    window_->commands().execute(command);
    choose("Python");
    ASSERT_TRUE(host_language_becomes("python"));
    std::filesystem::create_directories(scratch_ / "project");
    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    ASSERT_TRUE(wait_until([&] {
        return window_->bridge().host() &&
               window_->bridge().host()->state() == exthost::HostState::ready;
    }));
    ASSERT_TRUE(open(file));
    ASSERT_TRUE(host_language_becomes("typescript"));
    EXPECT_EQ(shown_language(), "TypeScript");
}

TEST_F(ChangeLanguageModeTest, TheChoiceIsNotWrittenToTheSettings) {
    settings_file_ = write("settings.json", "{}");
    create_window();
    ASSERT_TRUE(open(write("a.ts", "abc")));
    window_->commands().execute(command);
    choose("Python");
    EXPECT_EQ(shown_language(), "Python");
    EXPECT_EQ(platform::read_file(settings_file_).value_or("?"), "{}");
}

TEST_F(ChangeLanguageModeTest,
       TheAssociationEntryWritesTheSettingAndUpdatesTheOtherDocumentsOfTheExtension) {
    settings_file_ = write("settings.json", R"j({"files.autoSave": "off"})j");
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open(write("a.ts", "abc")));
    ASSERT_TRUE(open(write("b.ts", "abc")));
    ASSERT_TRUE(open(write("c.txt", "abc")));
    ASSERT_TRUE(open(scratch_ / "a.ts"));
    window_->commands().execute(command);
    const std::size_t listed = labels().size();
    choose("Configure");
    // The second list opens once the first has closed.
    ASSERT_TRUE(wait_until([&] { return window_->command_palette()->isVisible(); }));
    EXPECT_EQ(window_->command_palette()->items().size(), listed - 3)
        << "the languages, without the entries and the separator";
    EXPECT_EQ(window_->command_palette()->filter_field()->placeholderText(),
              "Select Language Mode to Associate with '.ts'");
    choose("Python");

    const std::string text = platform::read_file(settings_file_).value_or("");
    EXPECT_NE(text.find(R"j("*.ts":"python")j"), std::string::npos) << text;
    EXPECT_NE(text.find("files.autoSave"), std::string::npos) << text;
    EXPECT_TRUE(wait_until([&] { return host_language() == "python"; }));
    ASSERT_TRUE(open(scratch_ / "b.ts"));
    EXPECT_EQ(host_language(), "python");
    ASSERT_TRUE(open(scratch_ / "c.txt"));
    EXPECT_EQ(host_language(), "plaintext");
}

TEST_F(ChangeLanguageModeTest, TheAssociationEntryKeepsTheAssociationsThatAreThere) {
    settings_file_ = write("settings.json", R"j({"files.associations": {"*.cfg": "ini"}})j");
    create_window();
    ASSERT_TRUE(open(write("a.ts", "abc")));
    window_->commands().execute(command);
    choose("Configure");
    ASSERT_TRUE(wait_until([&] { return window_->command_palette()->isVisible(); }));
    choose("Markdown");
    const std::string text = platform::read_file(settings_file_).value_or("");
    EXPECT_NE(text.find(R"j("*.cfg":"ini")j"), std::string::npos) << text;
    EXPECT_NE(text.find(R"j("*.ts":"markdown")j"), std::string::npos) << text;
    EXPECT_EQ(shown_language(), "Markdown");
}

TEST_F(ChangeLanguageModeTest, TheLanguageItemOfTheStatusBarRunsTheCommand) {
    create_window();
    EXPECT_EQ(window_->status_bar().item("status.editor.language")->command, command);
}

TEST_F(ChangeLanguageModeTest, TheCommandIsInTheCommandPalette) {
    create_window();
    window_->commands().execute("workbench.action.showCommands");
    const auto& items = window_->command_palette()->items();
    EXPECT_NE(std::ranges::find(items, QString("Change Language Mode"), &ui::QuickPickItem::label),
              items.end());
}

class GoToTest : public MainWindowTest {
protected:
    static std::string numbered_lines(int count) {
        std::string text;
        for (int i = 0; i < count; ++i) {
            text += "line " + std::to_string(i) + "\n";
        }
        return text;
    }

    void open(const std::string& text) {
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", text).string())));
        window_->resize(900, 600);
        window_->show();
        QApplication::processEvents();
    }

    ui::QuickPick* pick() {
        return window_->command_palette();
    }
    QString label() {
        return pick()->list()->model()->index(0, 0).data().toString();
    }
    void type_in_pick(const char* text) {
        QTest::keyClicks(pick()->filter_field(), text);
    }
    core::Position caret() const {
        const core::Document& document = *window_->current_document();
        return document.text().position_at(document.selections().primary().active);
    }
    std::size_t history_size() const {
        return window_->navigation_history().selections().entries().size();
    }
};

TEST_F(GoToTest, TheGoMenuItemsAreEnabledAndShowTheirKeys) {
    create_window();
    QAction* line = menu_action("workbench.action.gotoLine");
    ASSERT_NE(line, nullptr);
    EXPECT_TRUE(line->isEnabled());
    EXPECT_TRUE(line->text().endsWith("\tCtrl+G")) << line->text().toStdString();
    QAction* bracket = menu_action("editor.action.jumpToBracket");
    ASSERT_NE(bracket, nullptr);
    EXPECT_TRUE(bracket->isEnabled());
    EXPECT_TRUE(bracket->text().endsWith("\tCtrl+Shift+\\")) << bracket->text().toStdString();
}

TEST_F(GoToTest, TheCommandOpensTheQuickPickWithAPrompt) {
    create_window();
    open(numbered_lines(40));
    EXPECT_TRUE(pick()->isHidden());
    menu_action("workbench.action.gotoLine")->trigger();
    ASSERT_TRUE(pick()->isVisible());
    EXPECT_EQ(pick()->filter_field()->text(), ":");
    EXPECT_EQ(pick()->filter_field()->placeholderText(), "Type a line number, then : and a column");
    EXPECT_EQ(label(), "Type a line number to go to (from 1 to 41).");
}

TEST_F(GoToTest, TheCaretFollowsTheTextAsItIsTypedAndTheLabelSaysWhatEnterDoes) {
    create_window();
    open(numbered_lines(40));
    window_->commands().execute("workbench.action.gotoLine");

    type_in_pick("12");
    EXPECT_EQ(caret(), (core::Position{11, 0}));
    EXPECT_EQ(label(), "Press 'Enter' to go to line 12 or enter colon : to add a column number.");
    type_in_pick(":");
    EXPECT_EQ(caret(), (core::Position{11, 0}));
    EXPECT_EQ(label(), "Press 'Enter' to go to line 12 or enter a column number (from 1 to 8).");
    type_in_pick("4");
    EXPECT_EQ(caret(), (core::Position{11, 3}));
    EXPECT_EQ(label(), "Press 'Enter' to go to line 12 at column 4.");

    QTest::keyClick(pick()->filter_field(), Qt::Key_Backspace);
    QTest::keyClick(pick()->filter_field(), Qt::Key_Backspace);
    EXPECT_EQ(caret(), (core::Position{11, 0}));
    EXPECT_EQ(label(), "Press 'Enter' to go to line 12 or enter colon : to add a column number.");
}

TEST_F(GoToTest, TheLineAndTheColumnAreKeptWithinTheDocumentAndNegativeNumbersCountFromTheEnd) {
    create_window();
    open(numbered_lines(40));
    window_->commands().execute("workbench.action.gotoLine");
    type_in_pick("999:999");
    EXPECT_EQ(caret(), (core::Position{40, 0}));
    for (int i = 0; i < 7; ++i) {
        QTest::keyClick(pick()->filter_field(), Qt::Key_Backspace);
    }
    type_in_pick("-2");
    EXPECT_EQ(caret(), (core::Position{39, 0}));
    type_in_pick(":-1");
    EXPECT_EQ(caret(), (core::Position{39, 6}));
}

TEST_F(GoToTest, EnterKeepsTheCaretAndClosesAndTheNewPlaceIsInTheHistory) {
    create_window();
    open(numbered_lines(40));
    const std::size_t before = history_size();
    window_->commands().execute("workbench.action.gotoLine");
    type_in_pick("5:3");
    EXPECT_EQ(history_size(), before);

    QTest::keyClick(pick()->filter_field(), Qt::Key_Return);
    EXPECT_TRUE(pick()->isHidden());
    EXPECT_EQ(caret(), (core::Position{4, 2}));
    EXPECT_EQ(history_size(), before + 1);
    EXPECT_TRUE(window_->view()->hasFocus());

    menu_action("workbench.action.navigateBack")->trigger();
    EXPECT_EQ(caret(), (core::Position{0, 0}));
}

TEST_F(GoToTest, EscapePutsTheCaretAndTheScrollBack) {
    create_window();
    open(numbered_lines(400));
    window_->view()->select_range(
        core::Selection::caret(window_->current_document()->text().offset_at({30, 2})));
    window_->view()->verticalScrollBar()->setValue(window_->view()->line_height() * 20);
    const int scroll = window_->view()->verticalScrollBar()->value();
    const std::size_t before = history_size();

    window_->commands().execute("workbench.action.gotoLine");
    type_in_pick("350");
    EXPECT_EQ(caret().line, 349U);
    EXPECT_NE(window_->view()->verticalScrollBar()->value(), scroll);

    QTest::keyClick(pick()->filter_field(), Qt::Key_Escape);
    EXPECT_TRUE(pick()->isHidden());
    EXPECT_EQ(caret(), (core::Position{30, 2}));
    EXPECT_EQ(window_->view()->verticalScrollBar()->value(), scroll);
    EXPECT_EQ(history_size(), before);
}

TEST_F(GoToTest, EscapeDuringASmoothMovementGoesWhereTheViewWasGoing) {
    create_window();
    open(numbered_lines(400));
    window_->change_setting("editor.smoothScrolling", true, "Smooth scrolling");
    QApplication::processEvents();
    ui::EditorView& view = *window_->view();
    // A clock that stands still keeps every movement where it began.
    view.set_scroll_clock([] { return std::int64_t{1000}; });
    QWheelEvent wheel(QPointF(50, 50), view.viewport()->mapToGlobal(QPointF(50, 50)), QPoint(),
                      QPoint(0, -120), Qt::NoButton, Qt::NoModifier, Qt::NoScrollPhase, false);
    QApplication::sendEvent(view.viewport(), &wheel);
    ASSERT_TRUE(view.scrolling());
    ASSERT_EQ(view.scroll_target().y(), 50);

    window_->commands().execute("workbench.action.gotoLine");
    type_in_pick("350");
    ASSERT_GT(view.scroll_target().y(), 50);

    QTest::keyClick(pick()->filter_field(), Qt::Key_Escape);
    EXPECT_FALSE(view.scrolling());
    EXPECT_EQ(view.verticalScrollBar()->value(), 50);

    // From rest, where the preview has not yet left the saved position.
    window_->commands().execute("workbench.action.gotoLine");
    type_in_pick("350");
    ASSERT_TRUE(view.scrolling());
    ASSERT_EQ(view.verticalScrollBar()->value(), 50);
    QTest::keyClick(pick()->filter_field(), Qt::Key_Escape);
    EXPECT_FALSE(view.scrolling());
    EXPECT_EQ(view.verticalScrollBar()->value(), 50);
}

TEST_F(GoToTest, EscapeBringsBackEveryCursor) {
    create_window();
    open(numbered_lines(40));
    const auto& text = window_->current_document()->text();
    window_->view()->select_ranges({core::Selection{text.offset_at({2, 1}), text.offset_at({2, 4})},
                                    core::Selection::caret(text.offset_at({9, 0}))},
                                   1);
    const auto before = window_->current_document()->selections();

    window_->commands().execute("workbench.action.gotoLine");
    type_in_pick("30");
    EXPECT_EQ(window_->current_document()->selections().all().size(), 1U);
    QTest::keyClick(pick()->filter_field(), Qt::Key_Escape);
    EXPECT_EQ(window_->current_document()->selections().all(), before.all());
    EXPECT_EQ(window_->current_document()->selections().primary_index(), before.primary_index());
}

TEST_F(GoToTest, EnterWithoutALineDoesNothingAndTheQuickPickStaysOpen) {
    create_window();
    open(numbered_lines(40));
    window_->view()->select_range(
        core::Selection::caret(window_->current_document()->text().offset_at({7, 0})));
    window_->commands().execute("workbench.action.gotoLine");
    QTest::keyClick(pick()->filter_field(), Qt::Key_Return);
    EXPECT_TRUE(pick()->isVisible());
    type_in_pick("x");
    QTest::keyClick(pick()->filter_field(), Qt::Key_Return);
    EXPECT_TRUE(pick()->isVisible());
    EXPECT_EQ(caret(), (core::Position{7, 0}));
}

TEST_F(GoToTest, ClearingTheNumberBringsTheCaretBackWhileTheQuickPickIsOpen) {
    create_window();
    open(numbered_lines(40));
    window_->view()->select_range(
        core::Selection::caret(window_->current_document()->text().offset_at({7, 0})));
    window_->commands().execute("workbench.action.gotoLine");
    type_in_pick("20");
    ASSERT_EQ(caret().line, 19U);
    QTest::keyClick(pick()->filter_field(), Qt::Key_Backspace);
    QTest::keyClick(pick()->filter_field(), Qt::Key_Backspace);
    EXPECT_EQ(caret(), (core::Position{7, 0}));
}

TEST_F(GoToTest, ThePreviewMakesNoPlaceOfItsOwnWhenItWasCancelled) {
    create_window();
    open(numbered_lines(400));
    window_->commands().execute("workbench.action.gotoLine");
    type_in_pick("300");
    QTest::keyClick(pick()->filter_field(), Qt::Key_Escape);
    for (const auto& entry : window_->navigation_history().selections().entries()) {
        EXPECT_LT(entry.selection.line(), 299U);
    }
}

TEST_F(GoToTest, AColumnCountsTabsAsFarAsTheNextTabStop) {
    create_window();
    open("\tindented\nplain\n");
    window_->commands().execute("workbench.action.gotoLine");
    type_in_pick("1:5");
    EXPECT_EQ(caret(), (core::Position{0, 1}));
    EXPECT_EQ(label(), "Press 'Enter' to go to line 1 at column 5.");
}

TEST_F(GoToTest, TheShortcutOpensTheQuickPickFromTheEditor) {
    create_window();
    open(numbered_lines(40));
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    QTest::keyClick(window_->view(), Qt::Key_G, Qt::ControlModifier);
    EXPECT_TRUE(pick()->isVisible());
}

TEST_F(GoToTest, GoToBracketMovesTheCaretToThePartner) {
    create_window();
    open("f(a, [b])\n");
    window_->view()->select_range(core::Selection::caret(1));
    menu_action("editor.action.jumpToBracket")->trigger();
    EXPECT_EQ(caret(), (core::Position{0, 8}));
    window_->commands().execute("editor.action.jumpToBracket");
    EXPECT_EQ(caret(), (core::Position{0, 1}));
}

TEST_F(GoToTest, GoToBracketOnEveryCursorAndTheShortcut) {
    create_window();
    open("(a) [b]\n");
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    window_->view()->select_ranges({core::Selection::caret(0), core::Selection::caret(4)}, 0);
    QTest::keyClick(window_->view(), Qt::Key_Backslash, Qt::ControlModifier | Qt::ShiftModifier);
    const auto carets = window_->current_document()->selections().all();
    ASSERT_EQ(carets.size(), 2U);
    EXPECT_EQ(carets[0], core::Selection::caret(2));
    EXPECT_EQ(carets[1], core::Selection::caret(6));
}

class UserFilesTest : public MainWindowTest {
protected:
    void SetUp() override {
        MainWindowTest::SetUp();
        settings_file_ = scratch_ / "config" / "settings.json";
        keybindings_file_ = scratch_ / "config" / "keybindings.json";
    }

    std::string shown_text() const {
        return current_text();
    }
    std::string shown_name() const {
        const auto path = window_->current_uri().file_path();
        return path ? path->filename().string() : "<not a file>";
    }
    std::string on_disk(const std::filesystem::path& file) const {
        return platform::read_file(file).value_or("<missing>");
    }
    std::size_t tabs_of(const std::filesystem::path& file) {
        return window_->editor_layout().locations(core::Uri::file(file)).size();
    }
};

TEST_F(UserFilesTest, TheItemsOfThePreferencesMenuAreEnabledAndShowTheirKeys) {
    create_window();
    QAction* settings = menu_action("workbench.action.openSettings");
    ASSERT_NE(settings, nullptr);
    EXPECT_TRUE(settings->isEnabled());
    EXPECT_TRUE(settings->text().endsWith("\tCtrl+,")) << settings->text().toStdString();
    QAction* shortcuts = menu_action("workbench.action.openGlobalKeybindings");
    ASSERT_NE(shortcuts, nullptr);
    EXPECT_TRUE(shortcuts->isEnabled());
    EXPECT_TRUE(shortcuts->text().endsWith("\tCtrl+K Ctrl+S")) << shortcuts->text().toStdString();
}

TEST_F(UserFilesTest, SettingsOpensTheSettingsFileWithItsText) {
    std::filesystem::create_directories(settings_file_.parent_path());
    write("config/settings.json", R"j({"editor.tabSize": 2})j");
    create_window();
    menu_action("workbench.action.openSettings")->trigger();
    EXPECT_EQ(shown_name(), "settings.json");
    EXPECT_EQ(shown_text(), R"j({"editor.tabSize": 2})j");
}

TEST_F(UserFilesTest, AMissingSettingsFileIsCreatedWithAnEmptyObjectEvenInAMissingDirectory) {
    create_window();
    ASSERT_FALSE(std::filesystem::exists(settings_file_.parent_path()));
    menu_action("workbench.action.openSettings")->trigger();
    EXPECT_EQ(on_disk(settings_file_), "{}\n");
    EXPECT_EQ(shown_name(), "settings.json");
    EXPECT_EQ(shown_text(), "{}\n");
    EXPECT_FALSE(window_->current_document()->is_dirty());
}

TEST_F(UserFilesTest, KeyboardShortcutsOpensTheKeybindingsFileAndCreatesItWithAnEmptyArray) {
    create_window();
    menu_action("workbench.action.openGlobalKeybindings")->trigger();
    EXPECT_EQ(on_disk(keybindings_file_), "[]\n");
    EXPECT_EQ(shown_name(), "keybindings.json");
    EXPECT_EQ(shown_text(), "[]\n");
}

TEST_F(UserFilesTest, AnExistingFileIsNotOverwritten) {
    std::filesystem::create_directories(keybindings_file_.parent_path());
    write("config/keybindings.json", "[ // mine\n]");
    create_window();
    window_->commands().execute("workbench.action.openGlobalKeybindings");
    EXPECT_EQ(on_disk(keybindings_file_), "[ // mine\n]");
    EXPECT_EQ(shown_text(), "[ // mine\n]");
}

TEST_F(UserFilesTest, OpeningTheFileAgainShowsTheTabItHas) {
    create_window();
    window_->commands().execute("workbench.action.openSettings");
    type("x");
    window_->commands().execute("workbench.action.files.newUntitledFile");
    window_->commands().execute("workbench.action.openSettings");
    EXPECT_EQ(tabs_of(settings_file_), 1U);
    EXPECT_EQ(shown_name(), "settings.json");
    EXPECT_EQ(shown_text().front(), 'x');
}

TEST_F(UserFilesTest, TheJsonCommandsOpenTheSameFilesAndAreInThePalette) {
    create_window();
    window_->commands().execute("workbench.action.openSettingsJson");
    EXPECT_EQ(shown_name(), "settings.json");
    window_->commands().execute("workbench.action.openGlobalKeybindingsFile");
    EXPECT_EQ(shown_name(), "keybindings.json");

    window_->commands().execute("workbench.action.showCommands");
    const auto& items = window_->command_palette()->items();
    for (const char* title : {"Open Settings", "Open User Settings (JSON)",
                              "Open Keyboard Shortcuts", "Open Keyboard Shortcuts (JSON)"}) {
        EXPECT_NE(std::ranges::find(items, QString(title), &ui::QuickPickItem::label), items.end())
            << title;
    }
}

TEST_F(UserFilesTest, WithoutAConfigurationFileTheWindowSaysSoAndOpensNothing) {
    settings_file_.clear();
    keybindings_file_.clear();
    create_window();
    const std::size_t tabs =
        window_->editor_layout().group(window_->editor_layout().focused())->tabs.size();
    window_->commands().execute("workbench.action.openSettings");
    window_->commands().execute("workbench.action.openGlobalKeybindings");
    EXPECT_EQ(window_->editor_layout().group(window_->editor_layout().focused())->tabs.size(),
              tabs);
    EXPECT_EQ(window_->status_bar().message(), "This window has no configuration directory");
}

TEST_F(UserFilesTest, AFileThatCannotBeCreatedIsReportedInTheStatusBar) {
    write("config", "this is a file, not a directory");
    create_window();
    window_->commands().execute("workbench.action.openSettings");
    EXPECT_TRUE(window_->status_bar().message().contains("cannot be created"));
    EXPECT_FALSE(std::filesystem::exists(settings_file_));
}

TEST_F(UserFilesTest, SavingTheSettingsFileChangesTheRunningWindow) {
    create_window();
    ASSERT_NE(window_->settings().editor().tab_size, 8);
    window_->commands().execute("workbench.action.openSettings");
    ASSERT_EQ(shown_name(), "settings.json");
    const core::Document& document = *window_->current_document();
    const std::vector<core::Edit> edits = {
        {0, document.text().size(), R"j({"editor.tabSize": 8})j"}};
    ASSERT_TRUE(window_->current_document()->apply_edits(edits).has_value());
    window_->commands().execute("workbench.action.files.save");
    EXPECT_TRUE(QTest::qWaitFor([&] { return window_->settings().editor().tab_size == 8; }, 5000));
}

TEST_F(UserFilesTest, SavingTheKeybindingsFileChangesTheMenusOfTheRunningWindow) {
    create_window();
    window_->commands().execute("workbench.action.openGlobalKeybindings");
    ASSERT_EQ(shown_name(), "keybindings.json");
    const core::Document& document = *window_->current_document();
    const std::vector<core::Edit> edits = {
        {0, document.text().size(),
         R"j([{"key": "ctrl+shift+9", "command": "workbench.action.togglePanel"}])j"}};
    ASSERT_TRUE(window_->current_document()->apply_edits(edits).has_value());
    window_->commands().execute("workbench.action.files.save");
    EXPECT_TRUE(QTest::qWaitFor(
        [&] {
            return menu_action("workbench.action.togglePanel")->text().endsWith("\tCtrl+Shift+9");
        },
        5000));
}

class ReopenTest : public MainWindowTest {
protected:
    core::Uri open(const std::string& name, const std::string& text = "text") {
        const auto path = write(name, text);
        EXPECT_TRUE(window_->open_file(QString::fromStdString(path.string())));
        return core::Uri::file(path);
    }
    void close(const core::Uri& uri) {
        const auto& tabs = window_->editor_layout().group(window_->editor_layout().focused())->tabs;
        const auto at = std::ranges::find(tabs, uri);
        ASSERT_NE(at, tabs.end());
        ASSERT_TRUE(window_->close_document(static_cast<std::size_t>(at - tabs.begin())));
    }
    void reopen() {
        QAction* item = menu_action("workbench.action.reopenClosedEditor");
        ASSERT_NE(item, nullptr);
        ASSERT_TRUE(item->isEnabled());
        item->trigger();
    }
    bool can_reopen() {
        QAction* item = menu_action("workbench.action.reopenClosedEditor");
        return item && item->isEnabled();
    }
    std::vector<core::Uri> tabs(workbench::GroupId group) const {
        return window_->editor_layout().group(group)->tabs;
    }
    bool has(workbench::GroupId group, const core::Uri& uri) const {
        const auto all = tabs(group);
        return std::ranges::find(all, uri) != all.end();
    }
    workbench::GroupId focused() const {
        return window_->editor_layout().focused();
    }
    const core::Uri& shown() const {
        return window_->current_uri();
    }
    core::Position caret() const {
        const core::Document& document = *window_->current_document();
        return document.text().position_at(document.selections().primary().active);
    }
};

TEST_F(ReopenTest, TheItemIsDisabledUntilAnEditorIsClosedAndShowsItsKey) {
    create_window();
    EXPECT_FALSE(can_reopen());
    const core::Uri a = open("a.txt");
    EXPECT_FALSE(can_reopen());
    close(a);
    EXPECT_TRUE(can_reopen());
    EXPECT_TRUE(
        menu_action("workbench.action.reopenClosedEditor")->text().endsWith("\tCtrl+Shift+T"))
        << menu_action("workbench.action.reopenClosedEditor")->text().toStdString();
}

TEST_F(ReopenTest, TheClosedEditorComesBackAtItsPlaceWithItsSelection) {
    create_window();
    const core::Uri a = open("a.txt", "one\ntwo\nthree\n");
    const core::Uri b = open("b.txt");
    const core::Uri c = open("c.txt");
    window_->editor_layout().activate(focused(), 1);
    window_->view()->select_range(core::Selection{5, 9});
    close(b);
    ASSERT_EQ(std::ranges::count(tabs(focused()), b), 0);
    window_->editor_layout().activate(focused(), 0);

    reopen();
    const std::vector<core::Uri> now = tabs(focused());
    const auto at = std::ranges::find(now, b);
    ASSERT_NE(at, now.end());
    EXPECT_EQ(at - now.begin(), 2);
    EXPECT_EQ(shown(), b);
    EXPECT_FALSE(can_reopen());
    static_cast<void>(a);
    static_cast<void>(c);
}

TEST_F(ReopenTest, TheSelectionsOfTheClosedDocumentAreRestored) {
    create_window();
    const core::Uri a = open("a.txt", "one\ntwo\nthree\n");
    open("b.txt");
    window_->editor_layout().show(a);
    window_->view()->select_ranges({core::Selection{1, 2}, core::Selection{5, 9}}, 1);
    close(a);
    reopen();
    ASSERT_EQ(shown(), a);
    const core::Document& document = *window_->current_document();
    ASSERT_EQ(document.selections().all().size(), 2U);
    EXPECT_EQ(document.selections().all()[0], (core::Selection{1, 2}));
    EXPECT_EQ(document.selections().all()[1], (core::Selection{5, 9}));
    EXPECT_EQ(document.selections().primary_index(), 1U);
}

TEST_F(ReopenTest, RepeatingGoesFurtherBackInTheOrderTheEditorsWereClosed) {
    create_window();
    const core::Uri a = open("a.txt");
    const core::Uri b = open("b.txt");
    const core::Uri c = open("c.txt");
    close(a);
    close(c);
    close(b);

    reopen();
    EXPECT_EQ(shown(), b);
    reopen();
    EXPECT_EQ(shown(), c);
    reopen();
    EXPECT_EQ(shown(), a);
    EXPECT_FALSE(can_reopen());
}

TEST_F(ReopenTest, EditorsThatOneOperationClosedComeBackTogether) {
    create_window();
    const core::Uri a = open("a.txt");
    const core::Uri b = open("b.txt");
    const core::Uri c = open("c.txt");
    const core::Uri d = open("d.txt");
    close(d);
    window_->editor_layout().show(b);
    emit window_->editor_area()->close_others_requested(
        focused(), static_cast<int>(*window_->editor_layout().group(focused())->active));
    ASSERT_EQ(std::ranges::count(tabs(focused()), a), 0);

    reopen();
    const auto now = tabs(focused());
    EXPECT_NE(std::ranges::find(now, a), now.end());
    EXPECT_NE(std::ranges::find(now, c), now.end());
    EXPECT_EQ(std::ranges::count(now, d), 0);
    EXPECT_TRUE(can_reopen());
    reopen();
    EXPECT_TRUE(has(focused(), d));
}

TEST_F(ReopenTest, TheEditorGoesBackToItsGroupWhenTheGroupIsStillThere) {
    create_window();
    const core::Uri a = open("a.txt");
    const workbench::GroupId first = focused();
    window_->commands().execute("workbench.action.splitEditorRight");
    const workbench::GroupId second = focused();
    const core::Uri b = open("b.txt");
    open("c.txt");
    close(b);
    window_->editor_layout().focus(first);

    reopen();
    EXPECT_EQ(focused(), second);
    EXPECT_TRUE(has(second, b));
    EXPECT_EQ(std::ranges::count(tabs(first), b), 0);
    static_cast<void>(a);
}

TEST_F(ReopenTest, TheEditorsOfAClosedGroupComeBackInTheFocusedGroup) {
    create_window();
    open("a.txt");
    window_->commands().execute("workbench.action.splitEditorRight");
    const core::Uri b = open("b.txt");
    const workbench::GroupId second = focused();
    window_->commands().execute("workbench.action.closeGroup");
    ASSERT_EQ(window_->editor_layout().group_ids().size(), 1U);
    ASSERT_FALSE(window_->editor_layout().group(second));

    reopen();
    EXPECT_TRUE(has(focused(), b));
    EXPECT_EQ(shown(), b);
}

TEST_F(ReopenTest, AFileThatIsGoneIsSkippedWithAMessageAndTheOneBeforeItComesBack) {
    create_window();
    const core::Uri a = open("a.txt");
    const core::Uri b = open("b.txt");
    const core::Uri c = open("c.txt");
    close(a);
    close(b);
    std::filesystem::remove(*b.file_path());
    close(c);
    std::filesystem::remove(*c.file_path());

    reopen();
    EXPECT_EQ(shown(), a);
    EXPECT_EQ(window_->status_bar().message(), "b.txt no longer exists");
    EXPECT_FALSE(can_reopen());
}

TEST_F(ReopenTest, ADocumentThatIsOpenInItsGroupAgainIsSkippedForTheOneBeforeIt) {
    create_window();
    const core::Uri x = open("x.txt");
    const core::Uri a = open("a.txt");
    open("b.txt");
    close(x);
    close(a);
    open("a.txt");
    ASSERT_EQ(std::ranges::count(tabs(focused()), a), 1);

    reopen();
    EXPECT_EQ(std::ranges::count(tabs(focused()), a), 1);
    EXPECT_TRUE(has(focused(), x));
    EXPECT_EQ(shown(), x);
    EXPECT_FALSE(can_reopen());
}

TEST_F(ReopenTest, ChangesThatWereDiscardedWhenTheFileWasClosedAreNotBack) {
    create_window();
    const core::Uri a = open("a.txt", "abc");
    open("b.txt");
    window_->editor_layout().show(a);
    type("X");
    close(a);
    reopen();
    ASSERT_EQ(shown(), a);
    EXPECT_EQ(window_->current_document()->text().to_string(), "abc");
    EXPECT_FALSE(window_->current_document()->is_dirty());
}

TEST_F(ReopenTest, AnUntitledDocumentWithTextComesBackAsAnUnsavedOneWithTheSameText) {
    create_window();
    window_->commands().execute("workbench.action.files.newUntitledFile");
    const core::Uri untitled = shown();
    type("note");
    close(untitled);

    reopen();
    EXPECT_FALSE(shown().file_path());
    EXPECT_EQ(window_->current_document()->text().to_string(), "note");
    EXPECT_TRUE(window_->current_document()->is_dirty());
}

TEST_F(ReopenTest, AnEmptyUntitledDocumentIsNotRemembered) {
    create_window();
    window_->commands().execute("workbench.action.files.newUntitledFile");
    close(shown());
    EXPECT_FALSE(can_reopen());
}

TEST_F(ReopenTest, AtMostTwentyEditorsAreRemembered) {
    create_window();
    std::vector<core::Uri> files;
    for (int i = 0; i < 25; ++i) {
        files.push_back(open("f" + std::to_string(i) + ".txt"));
    }
    for (const core::Uri& file : files) {
        close(file);
    }
    int reopened = 0;
    while (can_reopen()) {
        reopen();
        ++reopened;
        ASSERT_LE(reopened, 30);
    }
    EXPECT_EQ(reopened, 20);
}

TEST_F(ReopenTest, TheShortcutReopensTheEditor) {
    create_window();
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    const core::Uri a = open("a.txt");
    open("b.txt");
    close(a);
    window_->view()->setFocus();
    QTest::keyClick(window_->view(), Qt::Key_T, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_TRUE(has(focused(), a));
}

class ThemePickerTest : public MainWindowTest {
protected:
    void start() {
        settings_file_ = write("settings.json", "{}");
        create_window();
        window_->resize(900, 600);
        window_->show();
        QApplication::processEvents();
    }

    ui::QuickPick* pick() {
        return window_->command_palette();
    }
    QString label_of(std::size_t item) const {
        return window_->command_palette()->items()[item].label;
    }
    // The position in the list of the theme, or of nothing.
    std::optional<std::size_t> item_of(const QString& label) const {
        const auto& items = window_->command_palette()->items();
        for (std::size_t i = 0; i < items.size(); ++i) {
            if (!items[i].separator && items[i].label == label) {
                return i;
            }
        }
        return std::nullopt;
    }
    QString chosen_label() const {
        const QModelIndex current = window_->command_palette()->list()->currentIndex();
        return current.data().toString();
    }
    void press(Qt::Key key) {
        QTest::keyClick(pick()->filter_field(), key);
    }
    std::string applied() const {
        return window_->themes().current();
    }
    QColor editor_background() const {
        return window_->colors().color("editor.background");
    }
    std::string settings_text() const {
        return platform::read_file(settings_file_).value_or("");
    }
};

TEST_F(ThemePickerTest, TheItemIsEnabledAndShowsItsKey) {
    start();
    QAction* item = menu_action("workbench.action.selectTheme");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    EXPECT_TRUE(item->text().endsWith("\tCtrl+K Ctrl+T")) << item->text().toStdString();
}

TEST_F(ThemePickerTest, TheQuickPickListsTheThemesInGroupsAndChoosesTheCurrentOne) {
    start();
    ASSERT_EQ(applied(), "Dark 2026");
    window_->commands().execute("workbench.action.selectTheme");
    ASSERT_TRUE(pick()->isVisible());
    EXPECT_EQ(pick()->filter_field()->placeholderText(),
              "Select Color Theme (Up/Down Keys to Preview)");

    std::vector<QString> headings;
    for (const ui::QuickPickItem& item : pick()->items()) {
        if (item.separator) {
            headings.push_back(item.label);
        }
    }
    EXPECT_EQ(headings,
              (std::vector<QString>{"dark themes", "light themes", "high contrast themes"}));
    EXPECT_EQ(pick()->shown_items().size(), window_->themes().themes().size());
    EXPECT_EQ(chosen_label(), "Dark 2026");
    EXPECT_EQ(label_of(1), "Dark 2026");
}

TEST_F(ThemePickerTest, TheThemeOfTheSettingsIsTheChosenOne) {
    settings_file_ = write("settings.json", R"j({"workbench.colorTheme": "Light Modern"})j");
    create_window();
    window_->commands().execute("workbench.action.selectTheme");
    EXPECT_EQ(chosen_label(), "Light Modern");
}

TEST_F(ThemePickerTest, MovingTheChosenRowPreviewsTheThemeWithoutChangingTheSettings) {
    start();
    const auto id_of_label = [&](const QString& label) {
        for (const ui::ThemeStore::Entry& entry : window_->themes().themes()) {
            if (QString::fromStdString(entry.label) == label) {
                return entry.id;
            }
        }
        return std::string();
    };
    window_->commands().execute("workbench.action.selectTheme");
    const QColor before = editor_background();
    for (int i = 0; i < 6; ++i) {
        press(Qt::Key_Down);
        EXPECT_EQ(applied(), id_of_label(chosen_label())) << i;
    }
    EXPECT_NE(applied(), "Dark 2026");
    EXPECT_NE(editor_background(), before);
    EXPECT_EQ(settings_text(), "{}");
    EXPECT_EQ(window_->settings().editor().color_theme, "Dark 2026");
    press(Qt::Key_Escape);
}

TEST_F(ThemePickerTest, EnterKeepsTheThemeAndWritesItToTheSettings) {
    start();
    window_->commands().execute("workbench.action.selectTheme");
    QTest::keyClicks(pick()->filter_field(), "Light Modern");
    ASSERT_EQ(applied(), "Light Modern");
    press(Qt::Key_Return);
    EXPECT_TRUE(pick()->isHidden());
    EXPECT_EQ(applied(), "Light Modern");
    EXPECT_NE(settings_text().find("\"workbench.colorTheme\": \"Light Modern\""), std::string::npos)
        << settings_text();
    EXPECT_EQ(window_->settings().editor().color_theme, "Light Modern");
}

TEST_F(ThemePickerTest, EscapeBringsTheThemeAndTheColorsBack) {
    start();
    const QColor before = editor_background();
    window_->commands().execute("workbench.action.selectTheme");
    QTest::keyClicks(pick()->filter_field(), "Light Modern");
    ASSERT_EQ(applied(), "Light Modern");
    ASSERT_NE(editor_background(), before);

    press(Qt::Key_Escape);
    EXPECT_TRUE(pick()->isHidden());
    EXPECT_EQ(applied(), "Dark 2026");
    EXPECT_EQ(editor_background(), before);
    EXPECT_EQ(settings_text(), "{}");
}

TEST_F(ThemePickerTest, TheFocusLeavingTheQuickPickPutsTheThemeBackToo) {
    start();
    window_->commands().execute("workbench.action.selectTheme");
    QTest::keyClicks(pick()->filter_field(), "High Contrast");
    ASSERT_NE(applied(), "Dark 2026");
    pick()->cancel();
    EXPECT_EQ(applied(), "Dark 2026");
}

TEST_F(ThemePickerTest, AThemeOfAnExtensionIsInTheListAndAThemeWithoutAFileCannotBeChosen) {
    start();
    window_->themes().add_themes({{.id = "ext.theme",
                                   .label = "Extension Theme",
                                   .kind = core::ThemeKind::light,
                                   .file = scratch_ / "missing-theme.json"}});
    window_->status_bar().clear_message();
    window_->commands().execute("workbench.action.selectTheme");
    const auto item = item_of("Extension Theme");
    ASSERT_TRUE(item.has_value());
    EXPECT_TRUE(pick()->items()[*item].disabled);

    QTest::keyClicks(pick()->filter_field(), "Extension");
    EXPECT_EQ(applied(), "Dark 2026");
    EXPECT_TRUE(window_->status_bar().message().isEmpty())
        << window_->status_bar().message().toStdString();
    press(Qt::Key_Return);
    EXPECT_TRUE(pick()->isVisible());
    EXPECT_EQ(settings_text(), "{}");
}

TEST_F(ThemePickerTest, WithNoThemesTheStatusBarSaysSoAndNothingOpens) {
    themes_directory_ = scratch_ / "no-themes";
    start();
    window_->status_bar().clear_message();
    window_->commands().execute("workbench.action.selectTheme");
    EXPECT_FALSE(pick()->isVisible());
    EXPECT_EQ(window_->status_bar().message(), "There are no color themes to choose from");
}

TEST_F(ThemePickerTest, TheCommandIsInThePaletteAndTheShortcutOpensTheQuickPick) {
    start();
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
    QTest::keyClick(window_->view(), Qt::Key_T, Qt::ControlModifier);
    EXPECT_TRUE(pick()->isVisible());
    EXPECT_EQ(label_of(1), "Dark 2026");
}

class NewWindowTest : public MainWindowTest {
protected:
    // Replaces the start of a process by a recorder of what would be started.
    void record_starts() {
        start_process_ =
            [this](const platform::ProcessSpec& spec) -> std::expected<std::int64_t, Error> {
            started_.push_back(spec);
            return 4242;
        };
    }

    std::vector<platform::ProcessSpec> started_;
};

TEST_F(NewWindowTest, TheItemIsEnabledAndShowsItsKey) {
    create_window();
    QAction* item = menu_action("workbench.action.newWindow");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    EXPECT_TRUE(item->text().endsWith("\tCtrl+Shift+N")) << item->text().toStdString();
}

TEST_F(NewWindowTest, TheCommandStartsTheProgramForAnEmptyWindowInADirectoryThatExists) {
    record_starts();
    executable_ = scratch_ / "stand-in";
    create_window();
    menu_action("workbench.action.newWindow")->trigger();

    ASSERT_EQ(started_.size(), 1U);
    const platform::ProcessSpec& spec = started_[0];
    EXPECT_EQ(spec.executable, scratch_ / "stand-in");
    EXPECT_EQ(spec.arguments, std::vector<std::string>{"--new-window"});
    ASSERT_TRUE(spec.working_directory.has_value());
    EXPECT_TRUE(std::filesystem::is_directory(*spec.working_directory));
    EXPECT_EQ(spec.environment, platform::current_environment());
}

TEST_F(NewWindowTest, WithoutAProgramGivenTheRunningOneIsStarted) {
    record_starts();
    create_window();
    window_->commands().execute("workbench.action.newWindow");
    ASSERT_EQ(started_.size(), 1U);
    EXPECT_EQ(started_[0].executable.string(),
              QCoreApplication::applicationFilePath().toStdString());
}

TEST_F(NewWindowTest, EachRunStartsAnotherProcessAndTheWindowThatAskedIsNotAffected) {
    record_starts();
    create_window();
    window_->show();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc").string())));
    type("x");
    const std::size_t documents = window_->open_document_count();

    window_->commands().execute("workbench.action.newWindow");
    window_->commands().execute("workbench.action.newWindow");
    EXPECT_EQ(started_.size(), 2U);
    EXPECT_TRUE(window_->isVisible());
    EXPECT_EQ(window_->open_document_count(), documents);
    EXPECT_EQ(current_text(), "xabc");
    EXPECT_TRUE(window_->current_document()->is_dirty());
}

TEST_F(NewWindowTest, AProgramThatCannotBeStartedIsReportedInTheStatusBar) {
    start_process_ = [](const platform::ProcessSpec&) -> std::expected<std::int64_t, Error> {
        return std::unexpected(Error{ErrorCode::io_error, "no such program"});
    };
    create_window();
    window_->commands().execute("workbench.action.newWindow");
    EXPECT_EQ(window_->status_bar().message(), "The new window cannot be started: no such program");
}

TEST_F(NewWindowTest, AWorkingDirectoryThatIsGoneIsReplacedByOneThatExists) {
    record_starts();
    create_window();
    const std::filesystem::path before = std::filesystem::current_path();
    const std::filesystem::path doomed = scratch_ / "doomed";
    std::filesystem::create_directories(doomed);
    std::filesystem::current_path(doomed);
    std::filesystem::remove(doomed);

    window_->commands().execute("workbench.action.newWindow");
    std::filesystem::current_path(before);
    ASSERT_EQ(started_.size(), 1U);
    ASSERT_TRUE(started_[0].working_directory.has_value());
    EXPECT_TRUE(std::filesystem::is_directory(*started_[0].working_directory));
}

TEST_F(NewWindowTest, TheStandInProgramIsAskedForAnEmptyWindowInADirectoryThatExists) {
    const auto output = scratch_ / "output.txt";
    const auto program = scratch_ / "stand-in.sh";
    ASSERT_TRUE(platform::write_file(program, "#!/bin/sh\necho \"$*\" > '" + output.string() +
                                                  "'\npwd >> '" + output.string() + "'\n")
                    .has_value());
    std::filesystem::permissions(program, std::filesystem::perms::owner_all);
    executable_ = program;
    create_window();
    window_->commands().execute("workbench.action.newWindow");

    std::vector<std::string> lines;
    EXPECT_TRUE(QTest::qWaitFor(
        [&] {
            lines.clear();
            std::ifstream in(output);
            for (std::string line; std::getline(in, line);) {
                lines.push_back(line);
            }
            return lines.size() == 2;
        },
        5000));
    ASSERT_EQ(lines.size(), 2U);
    EXPECT_EQ(lines[0], "--new-window");
    EXPECT_TRUE(std::filesystem::is_directory(lines[1])) << lines[1];
}

class SmartSelectTest : public MainWindowTest {
protected:
    void open(const std::string& text, std::vector<core::Selection> selections) {
        create_window();
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", text).string())));
        window_->resize(900, 600);
        window_->show();
        QApplication::processEvents();
        window_->view()->select_ranges(std::move(selections), 0);
    }

    std::vector<std::string> selected() const {
        const core::Document& document = *window_->current_document();
        std::vector<std::string> result;
        for (const core::Selection& selection : document.selections().all()) {
            result.push_back(
                document.text().slice(selection.start(), selection.end() - selection.start()));
        }
        return result;
    }
};

TEST_F(SmartSelectTest, TheSelectionMenuItemsAreEnabledAndShowTheirKeys) {
    open("f(a)\n", {core::Selection::caret(2)});
    QAction* expand = menu_action("editor.action.smartSelect.expand");
    ASSERT_NE(expand, nullptr);
    EXPECT_TRUE(expand->isEnabled());
    EXPECT_TRUE(expand->text().endsWith("\tShift+Alt+RightArrow")) << expand->text().toStdString();
    QAction* shrink = menu_action("editor.action.smartSelect.shrink");
    ASSERT_NE(shrink, nullptr);
    EXPECT_TRUE(shrink->isEnabled());
    EXPECT_TRUE(shrink->text().endsWith("\tShift+Alt+LeftArrow")) << shrink->text().toStdString();
}

TEST_F(SmartSelectTest, ExpandAndShrinkRunFromTheMenuAndThePalette) {
    open("f(ab, cd)\n", {core::Selection::caret(3)});
    menu_action("editor.action.smartSelect.expand")->trigger();
    EXPECT_EQ(selected(), (std::vector<std::string>{"ab"}));
    window_->commands().execute("editor.action.smartSelect.expand");
    EXPECT_EQ(selected(), (std::vector<std::string>{"ab, cd"}));
    menu_action("editor.action.smartSelect.shrink")->trigger();
    EXPECT_EQ(selected(), (std::vector<std::string>{"ab"}));
    window_->commands().execute("editor.action.smartSelect.shrink");
    EXPECT_TRUE(window_->current_document()->selections().primary().empty());
}

TEST_F(SmartSelectTest, EveryCursorExpandsAndTheShortcutsWork) {
    open("(a b) (c d)\n", {core::Selection::caret(1), core::Selection::caret(7)});
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    QTest::keyClick(window_->view(), Qt::Key_Right, Qt::ShiftModifier | Qt::AltModifier);
    EXPECT_EQ(selected(), (std::vector<std::string>({"a", "c"})));
    QTest::keyClick(window_->view(), Qt::Key_Right, Qt::ShiftModifier | Qt::AltModifier);
    EXPECT_EQ(selected(), (std::vector<std::string>({"a b", "c d"})));
    QTest::keyClick(window_->view(), Qt::Key_Left, Qt::ShiftModifier | Qt::AltModifier);
    EXPECT_EQ(selected(), (std::vector<std::string>({"a", "c"})));
}

TEST_F(SmartSelectTest, ShrinkAfterATypedCharacterDoesNothing) {
    open("foo bar\n", {core::Selection::caret(1)});
    window_->commands().execute("editor.action.smartSelect.expand");
    window_->commands().execute("editor.action.smartSelect.expand");
    ASSERT_EQ(selected(), (std::vector<std::string>{"foo bar"}));
    window_->view()->select_range(core::Selection::caret(3));
    window_->commands().execute("editor.action.smartSelect.shrink");
    EXPECT_EQ(window_->current_document()->selections().primary(), core::Selection::caret(3));
}

TEST_F(SmartSelectTest, ExpandingKeepsTheSelectionInView) {
    std::string text;
    for (int i = 0; i < 200; ++i) {
        text += "line" + std::to_string(i) + "\n";
    }
    open(text, {core::Selection::caret(2)});
    window_->commands().execute("editor.action.smartSelect.expand");
    ASSERT_EQ(window_->current_document()->selections().primary(), (core::Selection{0, 5}));
    EXPECT_EQ(window_->view()->verticalScrollBar()->value(), 0);
    window_->commands().execute("editor.action.smartSelect.expand");
    EXPECT_EQ(window_->current_document()->selections().primary(),
              (core::Selection{0, text.size()}));
    EXPECT_GT(window_->view()->verticalScrollBar()->value(), 0);
}

class HighlightingWindowTest : public MainWindowTest {
protected:
    bool open(const std::filesystem::path& path) {
        return window_->open_file(QString::fromStdString(path.string()));
    }

    std::shared_ptr<const core::Highlighter> shown_highlighter() {
        return window_->view()->highlighter();
    }

    // The scopes of the spans of a line of the shown highlighter.
    std::vector<std::string> scopes_of_line(std::size_t line) {
        std::vector<std::string> scopes;
        if (const auto highlighter = shown_highlighter()) {
            for (const core::HighlightSpan& span : highlighter->spans(line)) {
                scopes.emplace_back(span.scope);
            }
        }
        return scopes;
    }

    // Waits for the worker's results to reach the window until the shown document has spans on
    // `line`.
    bool spans_arrive_on(std::size_t line) {
        return wait_until([&] { return !scopes_of_line(line).empty(); });
    }

    void insert_into_shown_document(std::size_t offset, const std::string& text) {
        window_->view()->replace_ranges({{offset, offset, text}});
    }

    static std::string json_lines(int lines) {
        std::string out = "[\n";
        for (int i = 0; i < lines; ++i) {
            out += "  {\"key\": \"value\", \"n\": " + std::to_string(i) + "},\n";
        }
        return out + "  null\n]\n";
    }
};

#ifdef ANVIL_TREE_SITTER

TEST_F(HighlightingWindowTest, ADocumentInALanguageWithAGrammarIsHighlightedOffTheUiThread) {
    create_window();
    ASSERT_TRUE(open(write("a.json", "{\"key\": 12}\n")));
    ASSERT_NE(shown_highlighter(), nullptr);
    EXPECT_EQ(window_->highlighting().worker_count(), 1u);
    ASSERT_TRUE(spans_arrive_on(0));
    EXPECT_EQ(scopes_of_line(0), (std::vector<std::string>{"support.type.property-name.json",
                                                           "constant.numeric.json"}));
}

TEST_F(HighlightingWindowTest, FilesOfJsonWithCommentsAreHighlighted) {
    create_window();
    for (const char* name : {"settings.json", "tsconfig.json", "a.jsonc"}) {
        SCOPED_TRACE(name);
        ASSERT_TRUE(open(write(name, "// note\n{\"key\": 12}\n")));
        ASSERT_NE(shown_highlighter(), nullptr);
        ASSERT_TRUE(spans_arrive_on(0));
        EXPECT_EQ(scopes_of_line(0), (std::vector<std::string>{"comment.json.comments"}));
    }
}

TEST_F(HighlightingWindowTest, JavascriptAndTypescriptDocumentsAreHighlightedByTheirLanguage) {
    create_window();
    const struct {
        const char* file;
        const char* text;
        const char* first_scope;
    } cases[] = {
        {"a.js", "const x = 1;\n", "storage.type.js"},
        {"a.jsx", "const x = <a b=\"c\" />;\n", "storage.type.js.jsx"},
        {"a.ts", "interface A { b: string }\n", "storage.type.ts"},
        {"a.tsx", "const x: number = 1;\n", "storage.type.tsx"},
    };
    for (const auto& c : cases) {
        ASSERT_TRUE(open(write(c.file, c.text))) << c.file;
        ASSERT_NE(shown_highlighter(), nullptr) << c.file;
        ASSERT_TRUE(spans_arrive_on(0)) << c.file;
        EXPECT_EQ(scopes_of_line(0).front(), c.first_scope) << c.file;
    }
    EXPECT_EQ(window_->highlighting().worker_count(), 4u);
}

TEST_F(HighlightingWindowTest, MarkdownDocumentsAreHighlightedInTheBlocksAndInsideThem) {
    create_window();
    ASSERT_TRUE(open(write("a.md", "# Title\n\nA *word* and `code`.\n")));
    ASSERT_NE(shown_highlighter(), nullptr);
    ASSERT_TRUE(spans_arrive_on(2));
    EXPECT_EQ(scopes_of_line(0).front(), "markup.heading.markdown");
    EXPECT_EQ(scopes_of_line(2), (std::vector<std::string>{"markup.italic.markdown",
                                                           "markup.inline.raw.string.markdown"}));
}

TEST_F(HighlightingWindowTest, TypingInsideAMarkdownParagraphRecolorsItsSpans) {
    create_window();
    ASSERT_TRUE(open(write("a.md", "one *two* three\n")));
    ASSERT_TRUE(spans_arrive_on(0));
    ASSERT_EQ(scopes_of_line(0).size(), 1u);
    insert_into_shown_document(0, "**");
    ASSERT_TRUE(wait_until([&] {
        return scopes_of_line(0) == std::vector<std::string>{"markup.italic.markdown"} &&
               window_->current_document()->text().line(0) == "**one *two* three";
    }));
}

TEST_F(HighlightingWindowTest, CAndCppDocumentsAreHighlighted) {
    create_window();
    ASSERT_TRUE(open(write("a.c", "#include <stdio.h>\nint main(void) { return 0; }\n")));
    ASSERT_NE(shown_highlighter(), nullptr);
    ASSERT_TRUE(spans_arrive_on(1));
    EXPECT_EQ(scopes_of_line(0), (std::vector<std::string>{"keyword.control.directive.c",
                                                           "string.quoted.other.lt-gt.include.c"}));
    EXPECT_EQ(scopes_of_line(1).front(), "storage.type.c");

    ASSERT_TRUE(open(write("a.cpp", "class A { public: int f() const; };\n")));
    ASSERT_NE(shown_highlighter(), nullptr);
    ASSERT_TRUE(spans_arrive_on(0));
    EXPECT_EQ(scopes_of_line(0).front(), "storage.type.cpp");
    EXPECT_EQ(window_->highlighting().worker_count(), 2u);
}

// The samples of the grammars in a window with the theme of VS Code, to look at.
TEST_F(HighlightingWindowTest, TheSamplesAreShownInDarkAndLightModern) {
    for (const char* theme : {"Dark Modern", "Light Modern"}) {
        settings_file_ = write("settings.json",
                               std::string(R"j({"workbench.colorTheme": ")j") + theme + R"j("})j");
        create_window();
        window_->resize(900, 700);
        for (const char* sample :
             {"highlight_c_sample.c", "highlight_cpp_sample.cpp", "highlight_js_sample.js",
              "highlight_jsx_sample.jsx", "highlight_ts_sample.ts", "highlight_tsx_sample.tsx",
              "highlight_markdown_sample.md"}) {
            std::ifstream in(std::string(ANVIL_CORE_TEST_DATA_DIR) + "/" + sample,
                             std::ios::binary);
            std::stringstream text;
            text << in.rdbuf();
            ASSERT_TRUE(open(write(sample, text.str())));
            ASSERT_TRUE(spans_arrive_on(0));
            QTest::qWait(100);
            const QImage image = window_->grab().toImage();
            EXPECT_FALSE(image.isNull());
            if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
                QString name = QString("%1_%2.png").arg(sample).arg(theme);
                name.replace(' ', '_');
                image.save(QString::fromUtf8(directory) + "/" + name);
            }
        }
        window_.reset();
    }
}

TEST_F(HighlightingWindowTest, ADocumentInALanguageWithoutAGrammarCostsNothing) {
    create_window();
    ASSERT_TRUE(open(write("a.txt", "{\"key\": 12}\n")));
    EXPECT_EQ(shown_highlighter(), nullptr);
    EXPECT_EQ(window_->highlighting().worker_count(), 0u);
}

TEST_F(HighlightingWindowTest, TypedTextIsHighlightedWhenTheWorkerHasParsedIt) {
    create_window();
    ASSERT_TRUE(open(write("a.json", "[\n  1\n]\n")));
    ASSERT_TRUE(spans_arrive_on(1));
    insert_into_shown_document(4, "true, ");
    ASSERT_TRUE(wait_until([&] {
        return scopes_of_line(1) ==
               std::vector<std::string>{"constant.language.json", "constant.numeric.json"};
    }));
    EXPECT_EQ(window_->current_document()->text().line(1), "  true, 1");
}

TEST_F(HighlightingWindowTest, LinesBelowANewLineKeepTheirColorsWhileTheWorkerParses) {
    create_window();
    ASSERT_TRUE(open(write("a.json", "[\n  1,\n  null\n]\n")));
    ASSERT_TRUE(spans_arrive_on(2));
    ASSERT_EQ(scopes_of_line(2), (std::vector<std::string>{"constant.language.json"}));

    insert_into_shown_document(4, "\n");
    // Before any event is processed no result for the new version can have been delivered.
    EXPECT_EQ(scopes_of_line(3), (std::vector<std::string>{"constant.language.json"}));
}

namespace {

// A result with one span on the first line.
class OneSpan final : public core::Highlighter {
public:
    std::vector<core::HighlightSpan> spans(std::size_t line) const override {
        return line == 0 ? std::vector<core::HighlightSpan>{{0, 1, "invalid.test"}}
                         : std::vector<core::HighlightSpan>{};
    }
    std::string_view root_scope() const override {
        return "source.test";
    }
    std::uint64_t version() const override {
        return 1;
    }
};

class PaintsOnTheViewport : public QObject {
public:
    int paints = 0;

protected:
    bool eventFilter(QObject*, QEvent* event) override {
        paints += event->type() == QEvent::Paint ? 1 : 0;
        return false;
    }
};

} // namespace

TEST_F(HighlightingWindowTest, TheViewShowingADocumentRepaintsWhenSpansArriveForIt) {
    create_window();
    ASSERT_TRUE(open(write("a.json", "[1]\n")));
    ASSERT_TRUE(spans_arrive_on(0));
    QTest::qWait(50);
    PaintsOnTheViewport counter;
    window_->view()->viewport()->installEventFilter(&counter);

    const auto live = std::const_pointer_cast<core::LiveHighlighter>(
        std::dynamic_pointer_cast<const core::LiveHighlighter>(shown_highlighter()));
    ASSERT_NE(live, nullptr);
    ASSERT_TRUE(live->deliver(live->parsed_version(), std::make_shared<OneSpan>()));
    QApplication::processEvents();
    EXPECT_EQ(counter.paints, 0);
    emit window_->highlighting().spans_arrived(live.get());
    QApplication::processEvents();
    EXPECT_GE(counter.paints, 1);

    // An arrival for a highlighter that no view shows repaints nothing.
    counter.paints = 0;
    const core::LiveHighlighter other("source.test", 1);
    emit window_->highlighting().spans_arrived(&other);
    QApplication::processEvents();
    EXPECT_EQ(counter.paints, 0);
}

TEST_F(HighlightingWindowTest, ALanguageChangeSwitchesTheHighlighter) {
    create_window();
    ASSERT_TRUE(open(write("a.json", "[1]\n")));
    const auto first = shown_highlighter();
    ASSERT_NE(first, nullptr);

    window_->change_setting("files.associations", json{{"*.json", "plaintext"}});
    EXPECT_EQ(shown_highlighter(), nullptr);
    EXPECT_EQ(window_->highlighting().worker_count(), 0u);

    window_->change_setting("files.associations", json::object());
    ASSERT_NE(shown_highlighter(), nullptr);
    EXPECT_NE(shown_highlighter(), first);
    EXPECT_EQ(window_->highlighting().worker_count(), 1u);
    ASSERT_TRUE(spans_arrive_on(0));
}

TEST_F(HighlightingWindowTest, SavingAsAnotherNameChangesTheHighlighterToTheNewLanguages) {
    create_window();
    ASSERT_TRUE(open(write("a.txt", "[1]\n")));
    ASSERT_EQ(shown_highlighter(), nullptr);
    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "b.json").string())));
    ASSERT_NE(shown_highlighter(), nullptr);
    EXPECT_EQ(window_->highlighting().worker_count(), 1u);
    ASSERT_TRUE(spans_arrive_on(0));

    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "c.txt").string())));
    EXPECT_EQ(shown_highlighter(), nullptr);
    EXPECT_EQ(window_->highlighting().worker_count(), 0u);
}

TEST_F(HighlightingWindowTest, SavingAsAnotherNameOfTheSameLanguageKeepsTheHighlighter) {
    create_window();
    ASSERT_TRUE(open(write("a.json", "[1]\n")));
    const auto first = shown_highlighter();
    ASSERT_TRUE(window_->save_as(QString::fromStdString((scratch_ / "b.json").string())));
    EXPECT_EQ(shown_highlighter(), first);
    EXPECT_EQ(window_->highlighting().worker_count(), 1u);
}

TEST_F(HighlightingWindowTest, ClosingADocumentStopsItsWorker) {
    create_window();
    ASSERT_TRUE(open(write("a.json", json_lines(3000))));
    ASSERT_TRUE(open(write("b.json", json_lines(3000))));
    EXPECT_EQ(window_->highlighting().worker_count(), 2u);
    window_->commands().execute("workbench.action.closeActiveEditor");
    EXPECT_EQ(window_->highlighting().worker_count(), 1u);
    window_->commands().execute("workbench.action.closeActiveEditor");
    EXPECT_EQ(window_->highlighting().worker_count(), 0u);
}

TEST_F(HighlightingWindowTest, ADocumentOverTheSizeLimitIsNotHighlighted) {
    create_window();
    std::string big = "[";
    big.append(core::max_highlighted_bytes + 1, ' ');
    big += "]\n";
    ASSERT_TRUE(open(write("big.json", big)));
    EXPECT_EQ(shown_highlighter(), nullptr);
    EXPECT_EQ(window_->highlighting().worker_count(), 0u);
}

TEST_F(HighlightingWindowTest, ADocumentThatGrowsOverTheSizeLimitLosesItsHighlighter) {
    create_window();
    std::string nearly = "[";
    nearly.append(core::max_highlighted_bytes - 10, ' ');
    nearly += "]\n";
    ASSERT_TRUE(open(write("big.json", nearly)));
    ASSERT_NE(shown_highlighter(), nullptr);
    insert_into_shown_document(1, std::string(100, ' '));
    EXPECT_EQ(shown_highlighter(), nullptr);
    EXPECT_EQ(window_->highlighting().worker_count(), 0u);
}

TEST_F(HighlightingWindowTest, ALineOverTheLengthLimitIsNotHighlightedAndTheOthersAre) {
    create_window();
    std::string text = "[1";
    for (std::size_t i = 0; i < core::max_highlighted_line_units; ++i) {
        text += ",1";
    }
    text += "]\n[2]\n";
    ASSERT_TRUE(open(write("long.json", text)));
    ASSERT_TRUE(spans_arrive_on(1));
    EXPECT_TRUE(scopes_of_line(0).empty());
    EXPECT_EQ(scopes_of_line(1), std::vector<std::string>{"constant.numeric.json"});
}

TEST_F(HighlightingWindowTest, TypingInAHighlightedDocumentCostsAboutWhatItDoesInAPlainOne) {
    create_window();
    constexpr int keystrokes = 200;
    const auto time_typing = [&] {
        using clock = std::chrono::steady_clock;
        auto best = clock::duration::max();
        for (int round = 0; round < 5; ++round) {
            const auto start = clock::now();
            for (int i = 0; i < keystrokes; ++i) {
                type("x");
            }
            best = std::min(best, clock::now() - start);
        }
        return best;
    };
    for (const int lines : {200, 20000}) {
        const std::string text = json_lines(lines);
        ASSERT_TRUE(open(write("plain" + std::to_string(lines) + ".txt", text)));
        const auto plain = time_typing();
        ASSERT_TRUE(open(write("typed" + std::to_string(lines) + ".json", text)));
        ASSERT_NE(shown_highlighter(), nullptr);
        ASSERT_TRUE(spans_arrive_on(1));
        const auto highlighted = time_typing();
        EXPECT_LT(highlighted, plain * 3 + std::chrono::milliseconds(20))
            << lines << " lines: plain "
            << std::chrono::duration_cast<std::chrono::microseconds>(plain).count()
            << " us, highlighted "
            << std::chrono::duration_cast<std::chrono::microseconds>(highlighted).count() << " us";
    }
}

#else

TEST_F(HighlightingWindowTest, NeedsTheTreeSitterSources) {
    GTEST_SKIP() << "built without .deps/tree-sitter; run scripts/fetch-tree-sitter.sh";
}

#endif

class ZenModeTest : public PartPositionsTest {
protected:
    bool visible(ui::Part part) const {
        return window_->workbench()->is_visible(part);
    }
    void run(const char* id) {
        window_->commands().execute(id);
        QApplication::processEvents();
    }
    // The sidebar, the panel and the activity bar are shown, with a file open.
    void start_with_everything_shown(const std::string& settings = "{}") {
        start_with(settings);
        add_container();
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc\n").string())));
        window_->workbench()->set_visible(ui::Part::sidebar, true);
        window_->workbench()->set_visible(ui::Part::panel, true);
        QApplication::processEvents();
    }
    void focus_the_editor() {
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        ASSERT_TRUE(window_->view()->hasFocus());
    }
};

TEST_F(ZenModeTest, TheViewMenuItemsAreEnabledAndZenModeShowsItsKey) {
    start_with("{}");
    QAction* zen = menu_action("workbench.action.toggleZenMode");
    ASSERT_NE(zen, nullptr);
    EXPECT_TRUE(zen->isEnabled());
    EXPECT_TRUE(zen->text().endsWith("\tCtrl+K Z")) << zen->text().toStdString();
    EXPECT_FALSE(zen->isChecked());
    QAction* centered = menu_action("workbench.action.toggleCenteredLayout");
    ASSERT_NE(centered, nullptr);
    EXPECT_TRUE(centered->isEnabled());
    EXPECT_FALSE(centered->isChecked());
}

TEST_F(ZenModeTest, EnteringHidesThePartsCentersAndEntersFullScreenAndLeavingBringsThemBack) {
    start_with_everything_shown();
    ASSERT_TRUE(visible(ui::Part::activity_bar));
    ASSERT_TRUE(visible(ui::Part::status_bar));
    const bool tabs_were_shown = window_->editor_area()->focused_group()->tabs()->isVisible();
    ASSERT_FALSE(window_->isFullScreen());

    menu_action("workbench.action.toggleZenMode")->trigger();
    EXPECT_TRUE(window_->zen_mode_active());
    EXPECT_FALSE(visible(ui::Part::sidebar));
    EXPECT_FALSE(visible(ui::Part::panel));
    EXPECT_FALSE(visible(ui::Part::activity_bar));
    EXPECT_FALSE(visible(ui::Part::status_bar));
    EXPECT_TRUE(visible(ui::Part::editor));
    EXPECT_TRUE(window_->isFullScreen());
    EXPECT_TRUE(window_->editor_area()->centered());
    EXPECT_GT(window_->editor_area()->margin(), 0);
    EXPECT_TRUE(menu_action("workbench.action.toggleZenMode")->isChecked());
    EXPECT_TRUE(menu_action("workbench.action.toggleCenteredLayout")->isChecked());
    EXPECT_EQ(window_->editor_area()->focused_group()->tabs()->isVisible(), tabs_were_shown);

    menu_action("workbench.action.toggleZenMode")->trigger();
    EXPECT_FALSE(window_->zen_mode_active());
    EXPECT_TRUE(visible(ui::Part::sidebar));
    EXPECT_TRUE(visible(ui::Part::panel));
    EXPECT_TRUE(visible(ui::Part::activity_bar));
    EXPECT_TRUE(visible(ui::Part::status_bar));
    EXPECT_FALSE(window_->isFullScreen());
    EXPECT_FALSE(window_->editor_area()->centered());
    EXPECT_EQ(window_->editor_area()->margin(), 0);
    EXPECT_FALSE(menu_action("workbench.action.toggleZenMode")->isChecked());
}

TEST_F(ZenModeTest, APartThatWasHiddenBeforeStaysHiddenAfter) {
    start_with_everything_shown(R"j({"workbench.statusBar.visible": false})j");
    window_->workbench()->set_visible(ui::Part::sidebar, false);
    ASSERT_TRUE(visible(ui::Part::activity_bar));
    ASSERT_FALSE(visible(ui::Part::status_bar));
    run("workbench.action.toggleZenMode");
    run("workbench.action.toggleZenMode");
    EXPECT_FALSE(visible(ui::Part::sidebar));
    EXPECT_FALSE(visible(ui::Part::status_bar));
    EXPECT_TRUE(visible(ui::Part::panel));
    EXPECT_TRUE(visible(ui::Part::activity_bar));
}

TEST_F(ZenModeTest, AnActivityBarThatTheSettingHidesStaysHidden) {
    start_with_everything_shown(R"j({"workbench.activityBar.location": "hidden"})j");
    ASSERT_FALSE(visible(ui::Part::activity_bar));
    run("workbench.action.toggleZenMode");
    run("workbench.action.toggleZenMode");
    EXPECT_FALSE(visible(ui::Part::activity_bar));
}

TEST_F(ZenModeTest, ThePanelAloneStaysHiddenWhenOnlyTheSidebarWasShown) {
    start_with_everything_shown();
    window_->workbench()->set_visible(ui::Part::panel, false);
    run("workbench.action.toggleZenMode");
    run("workbench.action.toggleZenMode");
    EXPECT_TRUE(visible(ui::Part::sidebar));
    EXPECT_FALSE(visible(ui::Part::panel));
}

TEST_F(ZenModeTest, TheZenModeSettingsKeepWhatTheyAreTurnedOffFor) {
    start_with_everything_shown(R"j({"zenMode.fullScreen": false, "zenMode.centerLayout": false,
                                     "zenMode.hideStatusBar": false,
                                     "zenMode.hideActivityBar": false})j");
    run("workbench.action.toggleZenMode");
    EXPECT_TRUE(window_->zen_mode_active());
    EXPECT_FALSE(window_->isFullScreen());
    EXPECT_FALSE(window_->editor_area()->centered());
    EXPECT_TRUE(visible(ui::Part::status_bar));
    EXPECT_TRUE(visible(ui::Part::activity_bar));
    EXPECT_FALSE(visible(ui::Part::sidebar));
    EXPECT_FALSE(visible(ui::Part::panel));
}

TEST_F(ZenModeTest, ACenteredLayoutAndFullScreenThatWereOnBeforeStayOnAfter) {
    start_with_everything_shown();
    run("workbench.action.toggleCenteredLayout");
    run("workbench.action.toggleFullScreen");
    ASSERT_TRUE(window_->isFullScreen());
    ASSERT_TRUE(window_->editor_area()->centered());
    run("workbench.action.toggleZenMode");
    run("workbench.action.toggleZenMode");
    EXPECT_TRUE(window_->isFullScreen());
    EXPECT_TRUE(window_->editor_area()->centered());
}

TEST_F(ZenModeTest, LeavingFullScreenByHandLeavesZenModeWhenZenModeEnteredIt) {
    start_with_everything_shown();
    run("workbench.action.toggleZenMode");
    ASSERT_TRUE(window_->isFullScreen());
    run("workbench.action.toggleFullScreen");
    EXPECT_FALSE(window_->zen_mode_active());
    EXPECT_FALSE(window_->isFullScreen());
    EXPECT_TRUE(visible(ui::Part::sidebar));
    EXPECT_TRUE(visible(ui::Part::status_bar));
    EXPECT_FALSE(window_->editor_area()->centered());
}

TEST_F(ZenModeTest, LeavingFullScreenDoesNotLeaveZenModeWhenTheWindowWasFullScreenBefore) {
    start_with_everything_shown();
    run("workbench.action.toggleFullScreen");
    run("workbench.action.toggleZenMode");
    run("workbench.action.toggleFullScreen");
    EXPECT_TRUE(window_->zen_mode_active());
    EXPECT_FALSE(visible(ui::Part::sidebar));
}

TEST_F(ZenModeTest, ASettingChangedInZenModeDoesNotShowWhatZenModeHides) {
    start_with_everything_shown();
    run("workbench.action.toggleZenMode");
    window_->change_setting("workbench.statusBar.visible", true);
    window_->change_setting("workbench.activityBar.location", "default");
    EXPECT_FALSE(visible(ui::Part::status_bar));
    EXPECT_FALSE(visible(ui::Part::activity_bar));
    window_->change_setting("workbench.statusBar.visible", false);
    run("workbench.action.toggleZenMode");
    EXPECT_FALSE(visible(ui::Part::status_bar));
    EXPECT_TRUE(visible(ui::Part::activity_bar));
}

TEST_F(ZenModeTest, AToggleOfTheSidebarInZenModeStillWorks) {
    start_with_everything_shown();
    run("workbench.action.toggleZenMode");
    run("workbench.action.toggleSidebarVisibility");
    EXPECT_TRUE(visible(ui::Part::sidebar));
    run("workbench.action.toggleZenMode");
    EXPECT_TRUE(visible(ui::Part::sidebar));
}

TEST_F(ZenModeTest, ExitZenModeDoesNothingOutsideZenMode) {
    start_with_everything_shown();
    run("workbench.action.exitZenMode");
    EXPECT_FALSE(window_->zen_mode_active());
    EXPECT_TRUE(visible(ui::Part::sidebar));
    run("workbench.action.toggleZenMode");
    run("workbench.action.exitZenMode");
    EXPECT_FALSE(window_->zen_mode_active());
    EXPECT_TRUE(visible(ui::Part::sidebar));
}

TEST_F(ZenModeTest, TheKeysToggleZenModeAndEscapeTwiceLeavesIt) {
    start_with_everything_shown();
    focus_the_editor();
    QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
    QTest::keyClick(window_->view(), Qt::Key_Z);
    EXPECT_TRUE(window_->zen_mode_active());
    ASSERT_TRUE(window_->view()->hasFocus());

    QTest::keyClick(window_->view(), Qt::Key_Escape);
    EXPECT_TRUE(window_->zen_mode_active());
    QTest::keyClick(window_->view(), Qt::Key_Escape);
    EXPECT_FALSE(window_->zen_mode_active());
    EXPECT_TRUE(visible(ui::Part::sidebar));

    QTest::keyClick(window_->view(), Qt::Key_Escape);
    QTest::keyClick(window_->view(), Qt::Key_Escape);
    EXPECT_FALSE(window_->zen_mode_active());
}

TEST_F(ZenModeTest, AnEscapeThatDropsCursorsDoesNotCountTowardsLeaving) {
    start_with_everything_shown();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "abc def\n").string())));
    focus_the_editor();
    run("workbench.action.toggleZenMode");
    window_->view()->setFocus();
    window_->view()->select_ranges({core::Selection::caret(1), core::Selection::caret(5)}, 0);
    QTest::keyClick(window_->view(), Qt::Key_Escape);
    EXPECT_TRUE(window_->zen_mode_active());
    EXPECT_EQ(window_->current_document()->selections().all().size(), 1U);
    QTest::keyClick(window_->view(), Qt::Key_Escape);
    EXPECT_TRUE(window_->zen_mode_active());
    QTest::keyClick(window_->view(), Qt::Key_Escape);
    EXPECT_FALSE(window_->zen_mode_active());
}

TEST_F(ZenModeTest, TheEditorKeepsTheKeyboardFocusWhenTheSidebarThatHadItIsHidden) {
    start_with("{}");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc\n").string())));
    QLineEdit* field = nullptr;
    ui::ViewContainer container;
    container.id = "workbench.view.explorer";
    container.title = "Explorer";
    QPixmap pixmap(24, 24);
    pixmap.fill(Qt::black);
    container.icon = QIcon(pixmap);
    container.create = [&field] {
        field = new QLineEdit;
        return field;
    };
    window_->view_containers().add(std::move(container));
    window_->sidebar()->activate("workbench.view.explorer");
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    ASSERT_NE(field, nullptr);
    field->setFocus();
    ASSERT_TRUE(field->hasFocus());
    run("workbench.action.toggleZenMode");
    EXPECT_TRUE(window_->view()->hasFocus());
}

TEST_F(ZenModeTest, TheFocusStaysInAPartThatZenModeLeavesShown) {
    start_with_everything_shown();
    focus_the_editor();
    ui::FindBar* find_bar = window_->editor_area()->focused_group()->find_bar();
    find_bar->open();
    find_bar->find_field()->setFocus();
    ASSERT_TRUE(find_bar->find_field()->hasFocus());
    run("workbench.action.toggleZenMode");
    EXPECT_TRUE(find_bar->find_field()->hasFocus());
    run("workbench.action.toggleZenMode");
    EXPECT_TRUE(find_bar->find_field()->hasFocus());
}

TEST_F(ZenModeTest, EscapeWaitsForASecondKeyOnlyInZenMode) {
    start_with_everything_shown();
    focus_the_editor();
    QTest::keyClick(window_->view(), Qt::Key_Escape);
    EXPECT_FALSE(window_->status_bar().message().contains("Waiting"))
        << window_->status_bar().message().toStdString();

    run("workbench.action.toggleZenMode");
    window_->view()->setFocus();
    QTest::keyClick(window_->view(), Qt::Key_Escape);
    EXPECT_EQ(window_->status_bar().message(),
              "(Escape) was pressed. Waiting for second key of chord...");
}

class CenteredLayoutTest : public MainWindowTest {
protected:
    void start() {
        create_window();
        window_->resize(1000, 700);
        window_->show();
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "abc\n").string())));
        QApplication::processEvents();
    }
    void run(const char* id) {
        window_->commands().execute(id);
        QApplication::processEvents();
    }
    QRect group_rect() {
        QWidget* widget = window_->editor_area()->focused_group();
        return QRect(widget->mapTo(window_->editor_area(), QPoint(0, 0)), widget->size());
    }
};

TEST_F(CenteredLayoutTest, ASingleGroupHasEqualMarginsAtBothSides) {
    start();
    const int width = window_->editor_area()->width();
    ASSERT_EQ(group_rect().left(), 0);
    ASSERT_EQ(group_rect().width(), width);

    menu_action("workbench.action.toggleCenteredLayout")->trigger();
    EXPECT_TRUE(window_->editor_area()->centered());
    const int margin = window_->editor_area()->margin();
    EXPECT_EQ(margin, static_cast<int>(width * ui::EditorArea::centered_margin_ratio));
    EXPECT_GT(margin, 100);
    EXPECT_EQ(group_rect().left(), margin);
    EXPECT_EQ(width - group_rect().right() - 1, margin);
    EXPECT_TRUE(menu_action("workbench.action.toggleCenteredLayout")->isChecked());

    menu_action("workbench.action.toggleCenteredLayout")->trigger();
    EXPECT_EQ(group_rect().left(), 0);
    EXPECT_EQ(group_rect().width(), width);
    EXPECT_FALSE(menu_action("workbench.action.toggleCenteredLayout")->isChecked());
}

TEST_F(CenteredLayoutTest, TheMarginsFollowTheWidthOfTheArea) {
    start();
    run("workbench.action.toggleCenteredLayout");
    window_->resize(1400, 700);
    QApplication::processEvents();
    const int width = window_->editor_area()->width();
    EXPECT_EQ(window_->editor_area()->margin(),
              static_cast<int>(width * ui::EditorArea::centered_margin_ratio));
    EXPECT_EQ(group_rect().left(), window_->editor_area()->margin());
}

TEST_F(CenteredLayoutTest, SeveralGroupsHaveNoMarginsAndTheyComeBackWithOneGroup) {
    start();
    run("workbench.action.toggleCenteredLayout");
    ASSERT_GT(window_->editor_area()->margin(), 0);

    run("workbench.action.splitEditor");
    ASSERT_EQ(window_->editor_layout().group_ids().size(), 2U);
    EXPECT_EQ(window_->editor_area()->margin(), 0);
    EXPECT_TRUE(window_->editor_area()->centered());
    EXPECT_TRUE(menu_action("workbench.action.toggleCenteredLayout")->isChecked());
    EXPECT_EQ(window_->editor_area()->root_splitter()->width(), window_->editor_area()->width());

    run("workbench.action.closeGroup");
    ASSERT_EQ(window_->editor_layout().group_ids().size(), 1U);
    EXPECT_GT(window_->editor_area()->margin(), 0);
}

TEST_F(CenteredLayoutTest, TheMarginsHaveTheBackgroundOfTheEditor) {
    start();
    window_->colors().set_colors({{"editor.background", QColor("#336699")}});
    run("workbench.action.toggleCenteredLayout");
    const QImage image = window_->editor_area()->grab().toImage();
    ASSERT_GT(window_->editor_area()->margin(), 10);
    EXPECT_EQ(image.pixelColor(5, image.height() / 2), QColor("#336699"));
    EXPECT_EQ(image.pixelColor(image.width() - 5, image.height() / 2), QColor("#336699"));
}

class TabBarModeTest : public PartPositionsTest {
protected:
    void open_tabs(int count) {
        for (int i = 0; i < count; ++i) {
            ASSERT_TRUE(window_->open_file(
                QString::fromStdString(write("t" + std::to_string(i) + ".txt", "abc\n").string())));
        }
        QApplication::processEvents();
    }
    ui::TabStrip* strip() {
        return window_->editor_area()->focused_group()->tabs();
    }
    void run(const char* id) {
        window_->commands().execute(id);
        QApplication::processEvents();
    }
    bool checked(const char* command) {
        QAction* action = menu_action(command);
        return action && action->isChecked();
    }
    // Every tab of the strip has an area.
    bool all_tabs_shown() {
        for (int i = 0; i < strip()->count(); ++i) {
            if (strip()->tab_rect(i).isEmpty()) {
                return false;
            }
        }
        return strip()->count() > 0;
    }
    int tabs_with_an_area() {
        int shown = 0;
        for (int i = 0; i < strip()->count(); ++i) {
            shown += strip()->tab_rect(i).isEmpty() ? 0 : 1;
        }
        return shown;
    }
};

TEST_F(TabBarModeTest, TheTabBarMenuItemsAreEnabledAndCheckTheModeThatIsOn) {
    start_with("{}");
    for (const char* id : {"workbench.action.showMultipleEditorTabs",
                           "workbench.action.showEditorTab", "workbench.action.hideEditorTabs"}) {
        QAction* item = menu_action(id);
        ASSERT_NE(item, nullptr) << id;
        EXPECT_TRUE(item->isEnabled()) << id;
    }
    EXPECT_EQ(title_of("workbench.action.showMultipleEditorTabs"), "Multiple Tabs");
    EXPECT_EQ(title_of("workbench.action.showEditorTab"), "Single Tab");
    EXPECT_EQ(title_of("workbench.action.hideEditorTabs"), "Hidden");
    EXPECT_TRUE(checked("workbench.action.showMultipleEditorTabs"));
    EXPECT_FALSE(checked("workbench.action.showEditorTab"));
    EXPECT_FALSE(checked("workbench.action.hideEditorTabs"));
}

TEST_F(TabBarModeTest, EachModeShowsTheTabsItNames) {
    start_with("{}");
    open_tabs(4);
    ASSERT_GE(strip()->count(), 4);
    EXPECT_TRUE(all_tabs_shown());
    EXPECT_TRUE(strip()->isVisible());

    menu_action("workbench.action.showEditorTab")->trigger();
    EXPECT_TRUE(strip()->isVisible());
    EXPECT_TRUE(strip()->single());
    EXPECT_EQ(tabs_with_an_area(), 1);
    EXPECT_FALSE(strip()->tab_rect(strip()->current_index()).isEmpty());
    EXPECT_NE(settings_text().find("\"workbench.editor.showTabs\": \"single\""), std::string::npos);
    EXPECT_TRUE(checked("workbench.action.showEditorTab"));
    EXPECT_FALSE(checked("workbench.action.showMultipleEditorTabs"));

    menu_action("workbench.action.hideEditorTabs")->trigger();
    EXPECT_TRUE(strip()->isHidden());
    EXPECT_TRUE(window_->view()->isVisible());
    EXPECT_NE(settings_text().find("\"workbench.editor.showTabs\": \"none\""), std::string::npos);
    EXPECT_TRUE(checked("workbench.action.hideEditorTabs"));

    menu_action("workbench.action.showMultipleEditorTabs")->trigger();
    EXPECT_FALSE(strip()->isHidden());
    EXPECT_FALSE(strip()->single());
    EXPECT_TRUE(all_tabs_shown());
    EXPECT_TRUE(checked("workbench.action.showMultipleEditorTabs"));
}

TEST_F(TabBarModeTest, TheSingleTabFollowsTheActiveEditor) {
    start_with(R"j({"workbench.editor.showTabs": "single"})j");
    open_tabs(3);
    const int last = strip()->count() - 1;
    EXPECT_EQ(tabs_with_an_area(), 1);
    EXPECT_EQ(strip()->current_index(), last);
    run("workbench.action.previousEditor");
    EXPECT_EQ(strip()->current_index(), last - 1);
    EXPECT_EQ(tabs_with_an_area(), 1);
    EXPECT_FALSE(strip()->tab_rect(last - 1).isEmpty());
}

TEST_F(TabBarModeTest, TheModesApplyAtStartupAndToEveryGroupIncludingNewOnes) {
    start_with(R"j({"workbench.editor.showTabs": "none"})j");
    open_tabs(2);
    EXPECT_TRUE(strip()->isHidden());
    run("workbench.action.splitEditor");
    ASSERT_EQ(window_->editor_layout().group_ids().size(), 2U);
    for (ui::EditorGroupWidget* group : window_->editor_area()->groups()) {
        EXPECT_TRUE(group->tabs()->isHidden());
        EXPECT_TRUE(group->view()->isVisible() || group->is_empty());
    }
    run("workbench.action.showEditorTab");
    for (ui::EditorGroupWidget* group : window_->editor_area()->groups()) {
        EXPECT_EQ(group->tabs()->isHidden(), group->is_empty());
        EXPECT_TRUE(group->tabs()->single());
    }
}

TEST_F(TabBarModeTest, ASettingsFileEditedByHandChangesTheMode) {
    start_with("{}");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(settings_file_.string())));
    window_->change_setting("workbench.editor.showTabs", "none");
    EXPECT_TRUE(strip()->isHidden());
    window_->change_setting("workbench.editor.showTabs", "single");
    EXPECT_FALSE(strip()->isHidden());
    EXPECT_TRUE(strip()->single());
}

TEST_F(TabBarModeTest, AGroupWithoutTheStripKeepsItsEditorAndItsTabs) {
    start_with(R"j({"workbench.editor.showTabs": "none"})j");
    open_tabs(3);
    EXPECT_GE(strip()->count(), 3);
    EXPECT_EQ(window_->current_document()->text().to_string(), "abc\n");
    run("workbench.action.previousEditor");
    EXPECT_EQ(window_->current_uri().path.substr(window_->current_uri().path.rfind('/') + 1),
              "t1.txt");
    EXPECT_TRUE(window_->view()->isVisible());
}

class ZenTabBarModeTest : public TabBarModeTest {};

TEST_F(ZenTabBarModeTest, ZenModeShowsTabsAsZenModeShowTabsSaysAndTheTabBarModeComesBack) {
    start_with(R"j({"zenMode.showTabs": "single"})j");
    open_tabs(3);
    ASSERT_TRUE(all_tabs_shown());
    run("workbench.action.toggleZenMode");
    EXPECT_FALSE(strip()->isHidden());
    EXPECT_TRUE(strip()->single());
    EXPECT_EQ(tabs_with_an_area(), 1);
    run("workbench.action.toggleZenMode");
    EXPECT_FALSE(strip()->single());
    EXPECT_TRUE(all_tabs_shown());
}

TEST_F(ZenTabBarModeTest, ZenModeCanHideTheTabsWhileTheNormalModeShowsThem) {
    start_with(R"j({"zenMode.showTabs": "none"})j");
    open_tabs(2);
    run("workbench.action.toggleZenMode");
    EXPECT_TRUE(strip()->isHidden());
    run("workbench.action.toggleZenMode");
    EXPECT_FALSE(strip()->isHidden());
}

TEST_F(ZenTabBarModeTest, TheModeOfTheTabBarDoesNotChangeWhatZenModeShows) {
    start_with(R"j({"workbench.editor.showTabs": "none"})j");
    open_tabs(2);
    run("workbench.action.toggleZenMode");
    EXPECT_FALSE(strip()->isHidden());
    EXPECT_TRUE(all_tabs_shown());
    run("workbench.action.toggleZenMode");
    EXPECT_TRUE(strip()->isHidden());
}

TEST_F(ZenTabBarModeTest, TheZenCommandsWriteTheZenSettingAndCheckTheirItems) {
    start_with("{}");
    open_tabs(2);
    run("workbench.action.toggleZenMode");
    for (const char* id :
         {"workbench.action.zenShowMultipleEditorTabs", "workbench.action.zenShowEditorTab",
          "workbench.action.zenHideEditorTabs"}) {
        QAction* item = menu_action(id);
        ASSERT_NE(item, nullptr) << id;
        EXPECT_TRUE(item->isEnabled()) << id;
    }
    EXPECT_TRUE(checked("workbench.action.zenShowMultipleEditorTabs"));

    menu_action("workbench.action.zenShowEditorTab")->trigger();
    EXPECT_NE(settings_text().find("\"zenMode.showTabs\": \"single\""), std::string::npos);
    EXPECT_EQ(settings_text().find("workbench.editor.showTabs"), std::string::npos);
    EXPECT_TRUE(strip()->single());
    EXPECT_TRUE(checked("workbench.action.zenShowEditorTab"));

    menu_action("workbench.action.zenHideEditorTabs")->trigger();
    EXPECT_TRUE(strip()->isHidden());
    run("workbench.action.toggleZenMode");
    EXPECT_FALSE(strip()->isHidden());
    EXPECT_FALSE(strip()->single());
}

TEST_F(ZenTabBarModeTest, TheNormalCommandsWriteTheNormalSettingEvenInZenMode) {
    start_with("{}");
    open_tabs(2);
    run("workbench.action.toggleZenMode");
    run("workbench.action.hideEditorTabs");
    EXPECT_NE(settings_text().find("\"workbench.editor.showTabs\": \"none\""), std::string::npos);
    EXPECT_FALSE(strip()->isHidden());
    run("workbench.action.toggleZenMode");
    EXPECT_TRUE(strip()->isHidden());
}

class CommentCommandsTest : public MainWindowTest {
protected:
    void open(const char* name, const std::string& text) {
        create_window();
        window_->resize(900, 600);
        window_->show();
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write(name, text).string())));
        QApplication::processEvents();
    }
    std::string text() const {
        return window_->current_document()->text().to_string();
    }
    void select(std::vector<core::Selection> selections) {
        window_->view()->select_ranges(std::move(selections), 0);
    }
    void run(const char* id) {
        window_->commands().execute(id);
    }
    QString message() const {
        return window_->status_bar().message();
    }
};

TEST_F(CommentCommandsTest, TheEditMenuItemsAreEnabledAndShowTheirKeys) {
    create_window();
    QAction* line = menu_action("editor.action.commentLine");
    ASSERT_NE(line, nullptr);
    EXPECT_TRUE(line->isEnabled());
    EXPECT_TRUE(line->text().endsWith("\tCtrl+/")) << line->text().toStdString();
    QAction* block = menu_action("editor.action.blockComment");
    ASSERT_NE(block, nullptr);
    EXPECT_TRUE(block->isEnabled());
    EXPECT_TRUE(block->text().endsWith("\tCtrl+Shift+A")) << block->text().toStdString();
}

TEST_F(CommentCommandsTest, ToggleLineCommentAddsAndRemovesTheTokenOfTheLanguage) {
    open("a.py", "x = 1\n    y = 2\n");
    select({core::Selection{0, 14}});
    menu_action("editor.action.commentLine")->trigger();
    EXPECT_EQ(text(), "# x = 1\n#     y = 2\n");
    menu_action("editor.action.commentLine")->trigger();
    EXPECT_EQ(text(), "x = 1\n    y = 2\n");
}

TEST_F(CommentCommandsTest, EachCommandIsOneUndoStep) {
    open("a.py", "a\nb\nc\n");
    select({core::Selection{0, 4}});
    run("editor.action.commentLine");
    ASSERT_EQ(text(), "# a\n# b\nc\n");
    run("undo");
    EXPECT_EQ(text(), "a\nb\nc\n");
    run("redo");
    EXPECT_EQ(text(), "# a\n# b\nc\n");
}

TEST_F(CommentCommandsTest, AddAndRemoveLineCommentForceTheirDirection) {
    open("a.py", "# a\n# b\n");
    select({core::Selection{0, 6}});
    run("editor.action.addCommentLine");
    EXPECT_EQ(text(), "# # a\n# # b\n");
    run("editor.action.removeCommentLine");
    EXPECT_EQ(text(), "# a\n# b\n");
    run("editor.action.removeCommentLine");
    EXPECT_EQ(text(), "a\nb\n");
    run("editor.action.removeCommentLine");
    EXPECT_EQ(text(), "a\nb\n");
}

TEST_F(CommentCommandsTest, RemoveLineCommentRemovesWhereToggleWouldAdd) {
    open("a.py", "# a\nb\n");
    select({core::Selection{0, 6}});
    run("editor.action.removeCommentLine");
    EXPECT_EQ(text(), "a\nb\n");
}

TEST_F(CommentCommandsTest, ToggleBlockCommentWrapsTheSelectionAndUnwrapsIt) {
    open("a.html", "<p>hello</p>\n");
    select({core::Selection{3, 8}});
    menu_action("editor.action.blockComment")->trigger();
    EXPECT_EQ(text(), "<p><!-- hello --></p>\n");
    const core::Selection selected = window_->current_document()->selections().primary();
    EXPECT_EQ(text().substr(selected.start(), selected.end() - selected.start()), "hello");
    menu_action("editor.action.blockComment")->trigger();
    EXPECT_EQ(text(), "<p>hello</p>\n");
}

TEST_F(CommentCommandsTest, ALanguageWithOnlyABlockCommentGetsThatAroundTheLine) {
    open("a.html", "<p>hello</p>\n");
    select({core::Selection::caret(0)});
    run("editor.action.commentLine");
    EXPECT_EQ(text(), "<!-- <p>hello</p> -->\n");
}

TEST_F(CommentCommandsTest, ALanguageWithoutTokensChangesNothingAndSaysSo) {
    open("a.txt", "hello\n");
    run("editor.action.commentLine");
    EXPECT_EQ(text(), "hello\n");
    EXPECT_EQ(message(), "Plain Text has no comment tokens.");
}

TEST_F(CommentCommandsTest, ALanguageWithoutABlockCommentSaysSoForTheBlockCommand) {
    open("Makefile", "all:\n\ttrue\n");
    run("editor.action.blockComment");
    EXPECT_EQ(text(), "all:\n\ttrue\n");
    EXPECT_EQ(message(), "Makefile has no block comment.");
}

TEST_F(CommentCommandsTest, ATokenThatTheLanguageWantsInTheFirstColumnGoesThere) {
    open("Makefile", "all:\n\ttrue\n");
    select({core::Selection{6, 6}});
    run("editor.action.commentLine");
    EXPECT_EQ(text(), "all:\n# \ttrue\n");
}

TEST_F(CommentCommandsTest, EveryCursorCommentsItsLine) {
    open("a.py", "a\nb\nc\n");
    select({core::Selection::caret(0), core::Selection::caret(2), core::Selection::caret(4)});
    run("editor.action.commentLine");
    EXPECT_EQ(text(), "# a\n# b\n# c\n");
}

TEST_F(CommentCommandsTest, CursorsOnTheLineOfTheFirstCursorShareIt) {
    open("a.py", "one two three\nnext\n");
    select({core::Selection::caret(0), core::Selection::caret(4), core::Selection::caret(8)});
    run("editor.action.commentLine");
    EXPECT_EQ(text(), "# one two three\nnext\n");
}

TEST_F(CommentCommandsTest,
       CursorsOnALaterLineThatTheFirstCursorIsNotOnCommentItOnceForEachAsInVsCode) {
    open("a.py", "a\nb c\n");
    select({core::Selection::caret(0), core::Selection::caret(2), core::Selection::caret(4)});
    run("editor.action.commentLine");
    EXPECT_EQ(text(), "# a\n# # b c\n");
}

TEST_F(CommentCommandsTest, ThePythonKeysAndTheShortcutRunTheCommands) {
    open("a.py", "a\n");
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    QTest::keyClick(window_->view(), Qt::Key_Slash, Qt::ControlModifier);
    EXPECT_EQ(text(), "# a\n");
    QTest::keyClick(window_->view(), Qt::Key_Slash, Qt::ControlModifier);
    EXPECT_EQ(text(), "a\n");
    QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
    QTest::keyClick(window_->view(), Qt::Key_C, Qt::ControlModifier);
    EXPECT_EQ(text(), "# a\n");
    QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
    QTest::keyClick(window_->view(), Qt::Key_U, Qt::ControlModifier);
    EXPECT_EQ(text(), "a\n");
    QTest::keyClick(window_->view(), Qt::Key_A, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(text(), "\"\"\"  \"\"\"a\n") << text();
}

TEST_F(CommentCommandsTest, TheSettingsDecideTheSpaceAndTheEmptyLines) {
    settings_file_ = write("settings.json", R"j({"editor.comments.insertSpace": false,
                                               "editor.comments.ignoreEmptyLines": false})j");
    open("a.py", "a\n\nb\n");
    select({core::Selection{0, 4}});
    run("editor.action.commentLine");
    EXPECT_EQ(text(), "#a\n#\n#b\n");
}

TEST_F(CommentCommandsTest, TheTabSizeAlignsTheTokensOfIndentedLines) {
    // Without detection, which reads a width of 2 from this text.
    settings_file_ =
        write("settings.json", R"j({"editor.tabSize": 4, "editor.detectIndentation": false})j");
    open("a.py", "\t\tx\n    y\n");
    select({core::Selection{0, 11}});
    run("editor.action.commentLine");
    EXPECT_EQ(text(), "\t# \tx\n    # y\n");
    run("editor.action.commentLine");
    window_->change_setting("editor.tabSize", 8);
    select({core::Selection{0, 9}});
    run("editor.action.commentLine");
    EXPECT_EQ(text(), "# \t\tx\n#     y\n");
}

TEST_F(CommentCommandsTest, SelectionsThatEndAtTheStartOfALineLeaveItOut) {
    open("a.py", "a\nb\nc\n");
    select({core::Selection{0, 4}});
    run("editor.action.commentLine");
    EXPECT_EQ(text(), "# a\n# b\nc\n");
    const core::Selection selection = window_->current_document()->selections().primary();
    EXPECT_EQ(selection, (core::Selection{2, 8}));
}

class HelpMenuTest : public MainWindowTest {
protected:
    // The ids of the items of the Help menu as the user finds them, "-" for a separator.
    std::vector<std::string> help_items() {
        for (QAction* top : window_->menu_bar()->actions()) {
            QMenu* menu = top->menu();
            if (!menu || !top->text().remove(QLatin1Char('&')).startsWith("Help")) {
                continue;
            }
            emit menu->aboutToShow();
            std::vector<std::string> ids;
            for (QAction* action : menu->actions()) {
                ids.push_back(action->isSeparator() ? "-"
                                                    : action->data().toString().toStdString());
            }
            return ids;
        }
        return {};
    }
};

TEST_F(HelpMenuTest, ListsOnlyWhatAnvilProvides) {
    create_window();
    EXPECT_EQ(help_items(), (std::vector<std::string>{
                                "workbench.action.showCommands",
                                "workbench.action.openDocumentationUrl",
                                "-",
                                "workbench.action.keybindingsReference",
                                "-",
                                "workbench.action.openIssueReporter",
                                "-",
                                "workbench.action.openLicenseUrl",
                                "-",
                                "workbench.action.showAboutDialog",
                            }));
}

TEST_F(HelpMenuTest, ShowAllCommandsWorksAndTheMenuHasNoItemThatIsLeftOut) {
    create_window();
    QAction* all = menu_action("workbench.action.showCommands");
    ASSERT_NE(all, nullptr);
    EXPECT_TRUE(all->isEnabled());
    for (const std::string_view id : workbench::unprovided_menu_items()) {
        EXPECT_EQ(menu_action(std::string(id)), nullptr) << id;
    }
}

TEST_F(HelpMenuTest, AnItemThatIsLeftOutStaysOutWhenAnExtensionGivesItsCommand) {
    create_window();
    window_->commands().add("workbench.action.openWalkthrough", "Welcome",
                            [](const nlohmann::json&) {});
    EXPECT_EQ(menu_action("workbench.action.openWalkthrough"), nullptr);
    const std::vector<std::string> items = help_items();
    EXPECT_EQ(std::ranges::count(items, "workbench.action.openWalkthrough"), 0);
}

TEST_F(HelpMenuTest, TheOtherMenusAreAsTheyWere) {
    create_window();
    EXPECT_NE(menu_action("workbench.action.files.save"), nullptr);
    EXPECT_NE(menu_action("workbench.action.togglePanel"), nullptr);
    EXPECT_NE(menu_action("editor.action.selectAll"), nullptr);
}

// --- explorer ---

class ExplorerWindowTest : public MainWindowTest {
protected:
    void open_project() {
        const auto folder = scratch_ / "project";
        std::filesystem::create_directories(folder / "src");
        std::filesystem::create_directories(folder / "build");
        EXPECT_TRUE(platform::write_file(folder / "a.txt", "alpha").has_value());
        EXPECT_TRUE(platform::write_file(folder / "src" / "main.cpp", "int main;").has_value());
        EXPECT_TRUE(platform::write_file(folder / "build" / "out.o", "obj").has_value());
        workspace_ = *core::Workspace::open(folder);
    }

    ui::ExplorerView* show_explorer() {
        window_->resize(1000, 700);
        window_->sidebar()->activate("workbench.view.explorer");
        QApplication::processEvents();
        auto* explorer = qobject_cast<ui::ExplorerView*>(
            window_->sidebar()->container_widget("workbench.view.explorer"));
        settle(explorer);
        return explorer;
    }

    // The directories are read on worker threads: waits until none is being read.
    static void settle(ui::ExplorerView* explorer) {
        QElapsedTimer timer;
        timer.start();
        while (explorer && explorer->model()->loading() && timer.elapsed() < 10000) {
            QTest::qWait(10);
        }
    }

    static std::vector<std::string> names_of(const ui::ExplorerView* view) {
        std::vector<std::string> names;
        for (int row = 0; row < view->model()->rowCount(); ++row) {
            names.push_back(view->model()->index(row, 0).data().toString().toStdString());
        }
        return names;
    }
};

TEST_F(ExplorerWindowTest, TheExplorerIsTheFirstContainerOfTheSideBarAndIsMadeWhenFirstShown) {
    open_project();
    // A folder shows the side bar unless it was hidden there.
    state_directory_ = scratch_ / "state";
    std::filesystem::create_directories(state_directory_ / "workspaces");
    ASSERT_TRUE(platform::write_file(state_directory_ / "workspaces" / (workspace_->id + ".json"),
                                     R"({"layout.sidebar.visible": false})")
                    .has_value());
    create_window();
    const std::vector<const ui::ViewContainer*> containers =
        window_->view_containers().containers(ui::ViewContainerLocation::sidebar);
    ASSERT_FALSE(containers.empty());
    EXPECT_EQ(containers.front()->id, "workbench.view.explorer");
    EXPECT_EQ(containers.front()->title, "Explorer");
    EXPECT_FALSE(containers.front()->icon.isNull());
    EXPECT_EQ(window_->sidebar()->container_widget("workbench.view.explorer"), nullptr);

    ui::ExplorerView* explorer = show_explorer();
    ASSERT_NE(explorer, nullptr);
    EXPECT_EQ(window_->sidebar()->title(), "EXPLORER");
    EXPECT_EQ(explorer->folder_name(), "project");
    EXPECT_EQ(names_of(explorer), (std::vector<std::string>{"build", "src", "a.txt"}));

    explorer->tree()->expand(explorer->model()->index_of(workspace_->folder / "src"));
    settle(explorer);
    explorer->tree()->setCurrentIndex(
        explorer->model()->index_of(workspace_->folder / "src" / "main.cpp"));
    QApplication::processEvents();
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/explorer_window.png");
    }
}

TEST_F(ExplorerWindowTest, EnterOnAFileOpensItInATabThatIsTheActiveOne) {
    open_project();
    create_window();
    ui::ExplorerView* explorer = show_explorer();
    ASSERT_NE(explorer, nullptr);
    const std::size_t tabs_before = window_->open_document_count();

    explorer->tree()->setCurrentIndex(explorer->model()->index_of(workspace_->folder / "a.txt"));
    explorer->tree()->setFocus();
    QTest::keyClick(explorer->tree(), Qt::Key_Return);
    QApplication::processEvents();

    EXPECT_EQ(window_->open_document_count(), tabs_before + 1);
    EXPECT_EQ(window_->current_uri(), core::Uri::file(workspace_->folder / "a.txt"));
    EXPECT_EQ(current_text(), "alpha");
}

namespace {

// The Explorer selects the file of the active editor.
class RevealWindowTest : public ExplorerWindowTest {
protected:
    RevealWindowTest() {
        untitled_if_empty_ = false;
    }

    void create_with_explorer() {
        open_project();
        create_window();
        explorer_ = show_explorer();
        ASSERT_NE(explorer_, nullptr);
    }

    std::filesystem::path path(const char* name) const {
        return workspace_->folder / name;
    }
    void open(const char* name) {
        window_->open_file(QString::fromStdString(path(name).string()));
        QApplication::processEvents();
        settle(explorer_);
    }
    std::string selected() const {
        std::string names;
        for (const QModelIndex& row : explorer_->tree()->selectionModel()->selectedRows()) {
            names += row.data().toString().toStdString() + ";";
        }
        return names;
    }
    bool expanded(const char* name) const {
        return explorer_->tree()->isExpanded(explorer_->model()->index_of(path(name)));
    }

    ui::ExplorerView* explorer_ = nullptr;
};

TEST_F(RevealWindowTest, SwitchingEditorsSelectsTheFileAndKeepsTheFocusInTheEditor) {
    create_with_explorer();
    open("src/main.cpp");
    EXPECT_EQ(selected(), "main.cpp;");
    EXPECT_TRUE(expanded("src"));
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
    open("a.txt");
    EXPECT_EQ(selected(), "a.txt;");
    window_->commands().execute("workbench.action.previousEditor");
    QApplication::processEvents();
    EXPECT_EQ(selected(), "main.cpp;");
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/explorer_reveal.png");
    }
}

TEST_F(RevealWindowTest, AFileOutsideTheFolderAndAnUntitledOneChangeNothing) {
    create_with_explorer();
    open("a.txt");
    ASSERT_TRUE(platform::write_file(scratch_ / "outside.txt", "x").has_value());
    window_->open_file(QString::fromStdString((scratch_ / "outside.txt").string()));
    QApplication::processEvents();
    EXPECT_EQ(selected(), "a.txt;");
    new_untitled();
    EXPECT_EQ(selected(), "a.txt;");
}

TEST_F(RevealWindowTest, WithAutoRevealOffNothingIsSelected) {
    settings_file_ = scratch_ / "settings.json";
    ASSERT_TRUE(
        platform::write_file(settings_file_, R"({"explorer.autoReveal": false})").has_value());
    create_with_explorer();
    open("src/main.cpp");
    EXPECT_EQ(selected(), "");
    EXPECT_FALSE(expanded("src"));
}

TEST_F(RevealWindowTest, FocusNoScrollSelectsTheFileWithoutScrollingToIt) {
    settings_file_ = scratch_ / "settings.json";
    ASSERT_TRUE(platform::write_file(settings_file_, R"({"explorer.autoReveal": "focusNoScroll"})")
                    .has_value());
    open_project();
    for (int i = 100; i < 200; ++i) {
        ASSERT_TRUE(platform::write_file(path("src") / ("f" + std::to_string(i)), "x").has_value());
    }
    create_window();
    explorer_ = show_explorer();
    ASSERT_NE(explorer_, nullptr);
    open("src/f190");
    EXPECT_EQ(selected(), "f190;");
    EXPECT_EQ(explorer_->tree()->verticalScrollBar()->value(), 0);
}

TEST_F(RevealWindowTest, AnExplorerThatIsHiddenSelectsTheFileWhenItIsShown) {
    create_with_explorer();
    window_->commands().execute("workbench.action.toggleSidebarVisibility");
    QApplication::processEvents();
    ASSERT_FALSE(explorer_->isVisible());
    open("src/main.cpp");
    EXPECT_EQ(selected(), "");
    EXPECT_FALSE(expanded("src")) << "nothing is read for a view that is not in view";
    window_->commands().execute("workbench.action.toggleSidebarVisibility");
    QApplication::processEvents();
    settle(explorer_);
    EXPECT_EQ(selected(), "main.cpp;");
}

TEST_F(RevealWindowTest, AnExplorerMadeAfterTheEditorSelectsItsFile) {
    open_project();
    create_window();
    window_->commands().execute("workbench.action.toggleSidebarVisibility");
    QApplication::processEvents();
    window_->open_file(QString::fromStdString(path("src/main.cpp").string()));
    explorer_ = show_explorer();
    ASSERT_NE(explorer_, nullptr);
    EXPECT_EQ(selected(), "main.cpp;");
}

TEST_F(RevealWindowTest, TheRestoredEditorIsSelectedOnceTheFoldersAreRead) {
    state_directory_ = scratch_ / "state";
    create_with_explorer();
    open("src/main.cpp");
    ASSERT_TRUE(window_->close());
    window_.reset();
    create_window();
    explorer_ = show_explorer();
    ASSERT_NE(explorer_, nullptr);
    ASSERT_EQ(window_->current_uri(), core::Uri::file(path("src/main.cpp")));
    EXPECT_EQ(selected(), "main.cpp;");
}

class RevealExcludeWindowTest : public RevealWindowTest {
protected:
    void create_with_dependency(const char* settings) {
        settings_file_ = scratch_ / "settings.json";
        ASSERT_TRUE(platform::write_file(settings_file_, settings).has_value());
        open_project();
        std::filesystem::create_directories(path("node_modules/pkg"));
        ASSERT_TRUE(platform::write_file(path("node_modules/pkg/index.js"), "x").has_value());
        create_window();
        explorer_ = show_explorer();
        ASSERT_NE(explorer_, nullptr);
    }
};

TEST_F(RevealExcludeWindowTest, AFileOfADependencyIsNotRevealed) {
    create_with_dependency("{}");
    open("a.txt");
    open("node_modules/pkg/index.js");
    EXPECT_EQ(selected(), "a.txt;");
    EXPECT_FALSE(expanded("node_modules"));
}

TEST_F(RevealExcludeWindowTest, TheSettingTurnsADefaultOffAndAddsPatterns) {
    create_with_dependency(
        R"({"explorer.autoRevealExclude": {"**/node_modules": false, "src": true}})");
    open("node_modules/pkg/index.js");
    EXPECT_EQ(selected(), "index.js;");
    open("src/main.cpp");
    EXPECT_EQ(selected(), "index.js;");
    EXPECT_FALSE(expanded("src"));
    window_->change_setting("explorer.autoRevealExclude", nlohmann::json::object());
    open("a.txt");
    open("src/main.cpp");
    EXPECT_EQ(selected(), "main.cpp;");
}

TEST_F(RevealExcludeWindowTest, AnExcludedFileGivesUpTheWaitForTheOneBefore) {
    create_with_dependency("{}");
    open("a.txt");
    // `src` is read on a worker, whose result waits for the event loop.
    window_->open_file(QString::fromStdString(path("src/main.cpp").string()));
    open("node_modules/pkg/index.js");
    EXPECT_EQ(selected(), "a.txt;");
}

TEST_F(RevealExcludeWindowTest, AConditionIsReported) {
    create_with_dependency(R"({"explorer.autoRevealExclude": {"**/*.js": {"when": "x"}}})");
    EXPECT_TRUE(
        logger_->contains(core::LogLevel::warning, "explorer.autoRevealExclude", "settings"));
    window_->change_setting("explorer.autoReveal", true);
    EXPECT_EQ(std::ranges::count_if(logger_->entries(),
                                    [](const auto& entry) {
                                        return entry.message.find("explorer.autoRevealExclude") !=
                                               std::string::npos;
                                    }),
              1)
        << "settings that are read again repeat no warning";
}

// A single click in the Explorer opens a file in the preview tab of the focused group.
class PreviewWindowTest : public ExplorerWindowTest {
protected:
    PreviewWindowTest() {
        untitled_if_empty_ = false;
    }
    void SetUp() override {
        ExplorerWindowTest::SetUp();
        open_project();
        EXPECT_TRUE(platform::write_file(workspace_->folder / "b.txt", "beta").has_value());
    }
    void start() {
        create_window();
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        explorer_ = show_explorer();
        ASSERT_NE(explorer_, nullptr);
    }
    QPoint row_of(const char* name) const {
        const QModelIndex index = explorer_->model()->index_of(workspace_->folder / name);
        return explorer_->tree()->visualRect(index).center();
    }
    void click(const char* name) {
        QTest::mouseClick(explorer_->tree()->viewport(), Qt::LeftButton, Qt::NoModifier,
                          row_of(name));
        QApplication::processEvents();
    }
    void double_click(const char* name) {
        click(name);
        QTest::mouseDClick(explorer_->tree()->viewport(), Qt::LeftButton, Qt::NoModifier,
                           row_of(name));
        QApplication::processEvents();
    }
    const workbench::EditorGroup& group() const {
        return *window_->editor_layout().group(window_->editor_layout().focused());
    }
    std::vector<std::string> tabs() const {
        std::vector<std::string> names;
        for (const core::Uri& uri : group().tabs) {
            names.push_back(uri.file_path()->filename().string());
        }
        return names;
    }
    std::optional<std::string> preview() const {
        if (!group().preview) {
            return std::nullopt;
        }
        return group().preview->file_path()->filename().string();
    }
    // The titles that the strip draws in italics.
    std::vector<std::string> italic_titles() const {
        std::vector<std::string> titles;
        for (int i = 0; i < window_->tab_strip()->count(); ++i) {
            if (window_->tab_strip()->tab(i).preview) {
                titles.push_back(window_->tab_strip()->tab(i).title.toStdString());
            }
        }
        return titles;
    }

    ui::ExplorerView* explorer_ = nullptr;
};

} // namespace

TEST_F(PreviewWindowTest, ASingleClickOpensTheFileInAPreviewTabAndKeepsTheFocusInTheTree) {
    start();
    explorer_->tree()->setFocus();
    click("a.txt");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt"}));
    EXPECT_EQ(preview(), "a.txt");
    EXPECT_EQ(window_->current_uri(), core::Uri::file(workspace_->folder / "a.txt"));
    EXPECT_EQ(current_text(), "alpha");
    EXPECT_EQ(italic_titles(), (std::vector<std::string>{"a.txt"}));
    EXPECT_TRUE(explorer_->tree()->hasFocus());
    EXPECT_EQ(explorer_->tree()->currentIndex(),
              explorer_->model()->index_of(workspace_->folder / "a.txt"));
}

TEST_F(PreviewWindowTest, TheNextPreviewTakesThePlaceOfTheLastAndItsDocumentIsReleased) {
    start();
    click("a.txt");
    ASSERT_EQ(window_->open_document_count(), 1U);
    click("b.txt");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"b.txt"}));
    EXPECT_EQ(preview(), "b.txt");
    EXPECT_EQ(italic_titles(), (std::vector<std::string>{"b.txt"}));
    EXPECT_EQ(window_->open_document_count(), 1U);
    EXPECT_EQ(current_text(), "beta");
}

TEST_F(PreviewWindowTest, ADocumentThatAnotherTabStillShowsIsNotReleasedWhenItsPreviewIsReplaced) {
    start();
    click("a.txt");
    ASSERT_TRUE(window_->commands().execute("workbench.action.splitEditorRight"));
    const workbench::GroupId second = window_->editor_layout().focused();
    click("b.txt");
    ASSERT_EQ(group().id, second);
    EXPECT_EQ(window_->open_document_count(), 2U);
    window_->editor_layout().focus(window_->editor_layout().group_ids().front());
    click("b.txt");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"b.txt"}));
    EXPECT_EQ(window_->open_document_count(), 1U);
    EXPECT_EQ(
        window_->editor_layout().locations(core::Uri::file(workspace_->folder / "b.txt")).size(),
        2U);
}

TEST_F(PreviewWindowTest, ADoubleClickKeepsTheFileOpen) {
    start();
    double_click("a.txt");
    EXPECT_EQ(preview(), std::nullopt);
    EXPECT_TRUE(italic_titles().empty());
    EXPECT_EQ(window_->current_uri(), core::Uri::file(workspace_->folder / "a.txt"));
    click("b.txt");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "b.txt"}));
    EXPECT_EQ(preview(), "b.txt");
}

TEST_F(PreviewWindowTest, EnterOnAFileOpensAKeptTabAndTheEditorTakesTheFocus) {
    start();
    click("a.txt");
    explorer_->tree()->setFocus();
    QTest::keyClick(explorer_->tree(), Qt::Key_Return);
    QApplication::processEvents();
    EXPECT_EQ(preview(), std::nullopt);
    EXPECT_FALSE(explorer_->tree()->hasFocus());
    EXPECT_TRUE(window_->view()->hasFocus());
}

TEST_F(PreviewWindowTest, EditingThePreviewKeepsItOpen) {
    start();
    click("a.txt");
    type("x");
    EXPECT_EQ(preview(), std::nullopt);
    EXPECT_TRUE(italic_titles().empty());
    click("b.txt");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "b.txt"}));
}

TEST_F(PreviewWindowTest, ATabThatHasUnsavedChangesIsNeverReplaced) {
    start();
    click("a.txt");
    // A change that does not go through the window's own editing.
    const std::vector<core::Edit> insert = {{0, 0, "x"}};
    ASSERT_TRUE(window_->current_document()->apply_edits(insert).has_value());
    click("b.txt");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "b.txt"}));
    EXPECT_EQ(preview(), "b.txt");
    EXPECT_EQ(window_->open_document_count(), 2U);
}

TEST_F(PreviewWindowTest, KeepEditorKeepsThePreviewOpen) {
    start();
    click("a.txt");
    ASSERT_TRUE(window_->commands().execute("workbench.action.keepEditor"));
    EXPECT_EQ(preview(), std::nullopt);
    EXPECT_TRUE(italic_titles().empty());
}

TEST_F(PreviewWindowTest, ADoubleClickOnTheTabAndKeepOpenInItsMenuKeepThePreview) {
    start();
    click("a.txt");
    QTest::mouseDClick(window_->tab_strip(), Qt::LeftButton, Qt::NoModifier,
                       window_->tab_strip()->tab_rect(0).center());
    EXPECT_EQ(preview(), std::nullopt);
    click("b.txt");
    ASSERT_EQ(preview(), "b.txt");
    const auto menu = window_->tab_strip()->build_context_menu(1);
    for (QAction* action : menu->actions()) {
        if (action->text() == "Keep Open") {
            ASSERT_TRUE(action->isEnabled());
            action->trigger();
        }
    }
    EXPECT_EQ(preview(), std::nullopt);
}

TEST_F(PreviewWindowTest, ClickingAFileThatIsOpenInAKeptTabOnlyShowsIt) {
    start();
    double_click("a.txt");
    click("b.txt");
    ASSERT_EQ(preview(), "b.txt");
    click("a.txt");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "b.txt"}));
    EXPECT_EQ(preview(), "b.txt");
    EXPECT_EQ(window_->current_uri(), core::Uri::file(workspace_->folder / "a.txt"));
}

TEST_F(PreviewWindowTest, TheFileOfAnotherGroupOpensAgainInTheFocusedGroup) {
    start();
    double_click("a.txt");
    ASSERT_TRUE(window_->commands().execute("workbench.action.splitEditorRight"));
    const workbench::GroupId second = window_->editor_layout().focused();
    click("a.txt");
    EXPECT_EQ(window_->editor_layout().focused(), second);
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt"}));
    EXPECT_EQ(preview(), "a.txt");
}

TEST_F(PreviewWindowTest, WithPreviewsOffASingleClickOpensAKeptTabWithoutTheFocus) {
    settings_file_ = write("settings.json", R"j({"workbench.editor.enablePreview": false})j");
    start();
    explorer_->tree()->setFocus();
    click("a.txt");
    click("b.txt");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "b.txt"}));
    EXPECT_EQ(preview(), std::nullopt);
    EXPECT_TRUE(explorer_->tree()->hasFocus());
}

TEST_F(PreviewWindowTest, TurningPreviewsOffKeepsThePreviewsThatAreOpen) {
    start();
    click("a.txt");
    ASSERT_EQ(preview(), "a.txt");
    window_->change_setting("workbench.editor.enablePreview", false);
    EXPECT_EQ(preview(), std::nullopt);
    EXPECT_TRUE(italic_titles().empty());
    click("b.txt");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "b.txt"}));
}

TEST_F(ExplorerWindowTest, TheExpandModeSettingDecidesWhatOneClickOnAFolderDoes) {
    open_project();
    settings_file_ = write("settings.json", R"j({"workbench.tree.expandMode": "doubleClick"})j");
    create_window();
    ui::ExplorerView* explorer = show_explorer();
    ASSERT_NE(explorer, nullptr);
    const QModelIndex src = explorer->model()->index_of(workspace_->folder / "src");
    const auto click_name = [&] {
        const QRect row = explorer->tree()->visualRect(src);
        QTest::mouseClick(explorer->tree()->viewport(), Qt::LeftButton, Qt::NoModifier,
                          {row.left() + 26, row.center().y()});
        QApplication::processEvents();
    };
    click_name();
    EXPECT_FALSE(explorer->tree()->isExpanded(src));

    window_->change_setting("workbench.tree.expandMode", "singleClick");
    QTest::qWait(QApplication::doubleClickInterval() + 50);
    click_name();
    EXPECT_TRUE(explorer->tree()->isExpanded(src));
    window_->change_setting("workbench.tree.expandMode", "doubleClick");
    QTest::qWait(QApplication::doubleClickInterval() + 50);
    click_name();
    EXPECT_TRUE(explorer->tree()->isExpanded(src));
}

TEST_F(ExplorerWindowTest, TheCompactFoldersSettingDecidesWhetherSingleFoldersShareARow) {
    open_project();
    std::filesystem::create_directories(workspace_->folder / "pkg" / "inner");
    ASSERT_TRUE(platform::write_file(workspace_->folder / "pkg" / "inner" / "f.txt", "f"));
    settings_file_ = write("settings.json", R"j({"explorer.compactFolders": false})j");
    create_window();
    ui::ExplorerView* explorer = show_explorer();
    ASSERT_NE(explorer, nullptr);
    const auto open_pkg = [&] {
        explorer->tree()->expand(explorer->model()->index_of(workspace_->folder / "pkg"));
        for (int turn = 0; turn < 50; ++turn) {
            QApplication::processEvents();
        }
        settle(explorer);
        QApplication::processEvents();
    };
    const auto name = [&] {
        return explorer->model()->index_of(workspace_->folder / "pkg").data().toString();
    };
    open_pkg();
    EXPECT_EQ(name(), "pkg");

    window_->change_setting("explorer.compactFolders", true);
    EXPECT_TRUE(wait_until([&] { return name() == "pkg/inner"; }));
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        QApplication::processEvents();
        window_->grab().save(QString::fromUtf8(directory) + "/compact_folders.png");
    }
    window_->change_setting("explorer.compactFolders", false);
    EXPECT_TRUE(wait_until([&] { return name() == "pkg"; }));
}

TEST_F(ExplorerWindowTest, TheExcludeSettingHidesAFolderAndShowsItAgainWhenItChanges) {
    open_project();
    settings_file_ = write("settings.json", "{}");
    create_window();
    ui::ExplorerView* explorer = show_explorer();
    ASSERT_NE(explorer, nullptr);
    EXPECT_EQ(names_of(explorer), (std::vector<std::string>{"build", "src", "a.txt"}));
    explorer->tree()->expand(explorer->model()->index_of(workspace_->folder / "src"));
    settle(explorer);

    window_->change_setting("files.exclude", json{{"**/build", true}});
    QApplication::processEvents();
    EXPECT_EQ(names_of(explorer), (std::vector<std::string>{"src", "a.txt"}));
    EXPECT_TRUE(
        explorer->tree()->isExpanded(explorer->model()->index_of(workspace_->folder / "src")));

    window_->change_setting("files.exclude", json{{"**/build", false}, {"**/src", true}});
    QApplication::processEvents();
    EXPECT_EQ(names_of(explorer), (std::vector<std::string>{"build", "a.txt"}));

    window_->change_setting("files.exclude", json::object());
    QApplication::processEvents();
    EXPECT_EQ(names_of(explorer), (std::vector<std::string>{"build", "src", "a.txt"}));
}

TEST_F(ExplorerWindowTest, TheExcludeSettingThatIsSetBeforeTheExplorerIsShownApplies) {
    open_project();
    settings_file_ = write("settings.json", R"j({"files.exclude": {"**/build": true}})j");
    create_window();
    ui::ExplorerView* explorer = show_explorer();
    ASSERT_NE(explorer, nullptr);
    EXPECT_EQ(names_of(explorer), (std::vector<std::string>{"src", "a.txt"}));
}

TEST_F(ExplorerWindowTest, WithNoFolderTheExplorerOffersToOpenOneAndFollowsTheWorkspace) {
    open_project();
    int asked = 0;
    choose_folder_ = [&]() -> std::optional<std::filesystem::path> {
        ++asked;
        return std::nullopt;
    };
    workspace_.reset();
    create_window();
    ui::ExplorerView* explorer = show_explorer();
    ASSERT_NE(explorer, nullptr);
    EXPECT_FALSE(explorer->shows_folder());
    EXPECT_EQ(explorer->message()->text(), "You have not yet opened a folder.");

    QTest::mouseClick(explorer->open_folder_button(), Qt::LeftButton);
    QApplication::processEvents();
    EXPECT_EQ(asked, 1);

    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    QApplication::processEvents();
    settle(explorer);
    EXPECT_TRUE(explorer->shows_folder());
    EXPECT_EQ(explorer->folder_name(), "project");
    EXPECT_EQ(names_of(explorer), (std::vector<std::string>{"build", "src", "a.txt"}));

    window_->close_folder();
    QApplication::processEvents();
    EXPECT_FALSE(explorer->shows_folder());
    EXPECT_EQ(explorer->model()->rowCount(), 0);
}

class HelpPagesTest : public MainWindowTest {
protected:
    void run_item(const char* id) {
        QAction* item = menu_action(id);
        ASSERT_NE(item, nullptr) << id;
        EXPECT_TRUE(item->isEnabled()) << id;
        item->trigger();
    }
};

TEST_F(HelpPagesTest, TheThreeItemsAreEnabledAndHaveNoKey) {
    create_window();
    for (const char* id :
         {"workbench.action.openDocumentationUrl", "workbench.action.openIssueReporter",
          "workbench.action.openLicenseUrl"}) {
        QAction* item = menu_action(id);
        ASSERT_NE(item, nullptr) << id;
        EXPECT_TRUE(item->isEnabled()) << id;
        EXPECT_FALSE(item->text().contains(QLatin1Char('\t'))) << item->text().toStdString();
    }
}

TEST_F(HelpPagesTest, EachItemOpensItsPageAndNothingElse) {
    create_window();
    run_item("workbench.action.openDocumentationUrl");
    ASSERT_EQ(opened_urls_.size(), 1U);
    EXPECT_EQ(opened_urls_[0].toString(), "https://github.com/djangbahevans/project-anvil#readme");
    run_item("workbench.action.openIssueReporter");
    ASSERT_EQ(opened_urls_.size(), 2U);
    EXPECT_EQ(opened_urls_[1].toString(),
              "https://github.com/djangbahevans/project-anvil/issues/new");
    run_item("workbench.action.openLicenseUrl");
    ASSERT_EQ(opened_urls_.size(), 3U);
    EXPECT_EQ(opened_urls_[2].toString(),
              "https://github.com/djangbahevans/project-anvil/blob/main/LICENSE");
}

TEST_F(HelpPagesTest, TheCommandsOpenThePagesToo) {
    create_window();
    window_->commands().execute("workbench.action.openLicenseUrl");
    ASSERT_EQ(opened_urls_.size(), 1U);
    EXPECT_TRUE(opened_urls_[0].toString().endsWith("/LICENSE"));
    EXPECT_EQ(window_->status_bar().message(), "");
}

TEST_F(HelpPagesTest, ThePagesAreDifferentAndBelongToTheProject) {
    const std::vector<std::string_view> pages = {ui::documentation_url, ui::new_issue_url,
                                                 ui::license_url};
    for (std::size_t i = 0; i < pages.size(); ++i) {
        EXPECT_TRUE(pages[i].starts_with("https://github.com/djangbahevans/project-anvil"))
            << pages[i];
        for (std::size_t j = i + 1; j < pages.size(); ++j) {
            EXPECT_NE(pages[i], pages[j]);
        }
    }
}

TEST_F(HelpPagesTest, APageThatCannotBeOpenedIsReportedWithItsAddress) {
    open_url_works_ = false;
    create_window();
    window_->commands().execute("workbench.action.openIssueReporter");
    ASSERT_EQ(opened_urls_.size(), 1U);
    EXPECT_TRUE(window_->status_bar().message().contains(
        "https://github.com/djangbahevans/project-anvil/issues/new"))
        << window_->status_bar().message().toStdString();
}

class FollowLinkTest : public HelpPagesTest {
protected:
    // Clicks the button of the prompt that has `text`, once it is shown.
    void answer_with(const QString& text) {
        auto* timer = new QTimer(window_.get());
        timer->setInterval(5);
        QObject::connect(timer, &QTimer::timeout, timer, [this, timer, text] {
            if (auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())) {
                prompt_text_ = box->text() + "|" + box->informativeText();
                timer->deleteLater();
                for (QAbstractButton* button : box->buttons()) {
                    if (button->text().remove('&') == text) {
                        button->click();
                    }
                }
            }
        });
        timer->start();
    }
    void click_link(const QString& address) {
        Q_EMIT window_->view()->link_requested(address);
    }
    QString prompt_text_;
};

TEST_F(FollowLinkTest, AWebAddressIsOpenedInTheBrowserAfterAskingTheUser) {
    create_window();
    answer_with("Open");
    click_link("https://example.org/a?b=c");
    ASSERT_EQ(opened_urls_.size(), 1U);
    EXPECT_EQ(opened_urls_[0].toString(), "https://example.org/a?b=c");
    EXPECT_EQ(prompt_text_, "Do you want Anvil to open the external website?|"
                            "https://example.org/a?b=c");
}

TEST_F(FollowLinkTest, CancellingOpensNothing) {
    create_window();
    answer_with("Cancel");
    click_link("https://example.org/");
    EXPECT_TRUE(opened_urls_.empty());
    EXPECT_FALSE(prompt_text_.isEmpty()) << "it asked";
}

TEST_F(FollowLinkTest, CopyingPutsTheAddressOnTheClipboardAndOpensNothing) {
    create_window();
    QApplication::clipboard()->setText("before");
    answer_with("Copy");
    click_link("https://example.org/copied");
    EXPECT_TRUE(opened_urls_.empty());
    EXPECT_EQ(QApplication::clipboard()->text(), "https://example.org/copied");
}

TEST_F(FollowLinkTest, OnlyWebAndMailAddressesAreAskedAbout) {
    create_window();
    click_link("file:///etc/passwd");
    click_link("command:workbench.action.openSettings");
    click_link("javascript:alert(1)");
    EXPECT_TRUE(opened_urls_.empty());
    EXPECT_TRUE(prompt_text_.isEmpty()) << "nothing was asked";
    answer_with("Open");
    click_link("mailto:someone@example.org");
    ASSERT_EQ(opened_urls_.size(), 1U);
}

TEST_F(FollowLinkTest, AnAddressThatCannotBeOpenedIsReported) {
    open_url_works_ = false;
    create_window();
    answer_with("Open");
    click_link("https://example.org/x");
    EXPECT_TRUE(window_->status_bar().message().contains("https://example.org/x"))
        << window_->status_bar().message().toStdString();
}

class AboutDialogTest : public MainWindowTest {
protected:
    static std::vector<QMessageBox*> dialogs() {
        std::vector<QMessageBox*> found;
        for (QWidget* widget : QApplication::topLevelWidgets()) {
            if (auto* box = qobject_cast<QMessageBox*>(widget); box && box->isVisible()) {
                found.push_back(box);
            }
        }
        return found;
    }
};

TEST_F(AboutDialogTest, TheItemIsEnabledAndHasNoKey) {
    create_window();
    QAction* item = menu_action("workbench.action.showAboutDialog");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    EXPECT_FALSE(item->text().contains(QLatin1Char('\t'))) << item->text().toStdString();
}

TEST_F(AboutDialogTest, TheItemOpensADialogWithTheVersionsWithoutRunningANestedLoop) {
    create_window();
    menu_action("workbench.action.showAboutDialog")->trigger();
    const auto open = dialogs();
    ASSERT_EQ(open.size(), 1U);
    EXPECT_EQ(open[0]->windowTitle(), "About");
    EXPECT_EQ(open[0]->windowModality(), Qt::WindowModal);
    EXPECT_EQ(open[0]->parentWidget(), window_.get());
    const QString text = open[0]->text();
    EXPECT_TRUE(text.contains(QString::fromStdString("Version: " + ui::anvil_version())))
        << text.toStdString();
    EXPECT_TRUE(text.contains(QString("Qt: ") + qVersion())) << text.toStdString();
    EXPECT_TRUE(text.contains("VS Code extension host: not available")) << text.toStdString();
    EXPECT_TRUE(text.contains("MIT")) << text.toStdString();
    EXPECT_TRUE(text.contains(QString::fromUtf8(ui::project_url.data()))) << text.toStdString();
    EXPECT_NE(open[0]->button(QMessageBox::Ok), nullptr);
}

TEST_F(AboutDialogTest, ASecondRunWhileItIsOpenOpensNoSecondOne) {
    create_window();
    window_->commands().execute("workbench.action.showAboutDialog");
    window_->commands().execute("workbench.action.showAboutDialog");
    EXPECT_EQ(dialogs().size(), 1U);
}

TEST_F(AboutDialogTest, OKClosesItAndTheNextRunOpensANewOne) {
    create_window();
    window_->commands().execute("workbench.action.showAboutDialog");
    ASSERT_EQ(dialogs().size(), 1U);
    dialogs()[0]->button(QMessageBox::Ok)->click();
    QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    QApplication::processEvents();
    EXPECT_TRUE(dialogs().empty());
    window_->commands().execute("workbench.action.showAboutDialog");
    EXPECT_EQ(dialogs().size(), 1U);
}

TEST_F(AboutDialogTest, TheRunningExtensionHostsVersionIsShown) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto version = ui::read_vscode_version(ANVIL_VSCODE_DIR);
    ASSERT_TRUE(version.has_value());
    window_->commands().execute("workbench.action.showAboutDialog");
    ASSERT_EQ(dialogs().size(), 1U);
    EXPECT_TRUE(dialogs()[0]->text().contains(
        QString::fromStdString("VS Code extension host: " + *version)))
        << dialogs()[0]->text().toStdString();
}

TEST_F(ExplorerWindowTest, AWatchThatCannotStartIsReportedOnceInTheStatusBar) {
    open_project();
    int started = 0;
    explorer_watch_ = [&](const std::filesystem::path&)
        -> std::expected<std::unique_ptr<ui::DirectoryWatch>, Error> {
        ++started;
        return std::unexpected(
            Error{ErrorCode::limit_exceeded, "the system limit of watches is reached"});
    };
    create_window();
    ui::ExplorerView* explorer = show_explorer();
    ASSERT_NE(explorer, nullptr);
    EXPECT_EQ(started, 1);
    EXPECT_TRUE(window_->status_bar().message().contains("the system limit of watches"))
        << window_->status_bar().message().toStdString();
    EXPECT_TRUE(window_->status_bar().message().contains("Explorer"));
    EXPECT_EQ(names_of(explorer), (std::vector<std::string>{"build", "src", "a.txt"}));
}

class KeyboardShortcutsReferenceTest : public MainWindowKeysTest {
protected:
    void SetUp() override {
        MainWindowKeysTest::SetUp();
        keybindings_file_ = scratch_ / "config" / "keybindings.json";
        std::filesystem::create_directories(keybindings_file_.parent_path());
    }

    std::vector<std::string> lines() const {
        std::vector<std::string> result;
        std::istringstream stream(current_text());
        for (std::string line; std::getline(stream, line);) {
            result.push_back(line);
        }
        return result;
    }
    bool has_line(const std::string& line) const {
        const auto all = lines();
        return std::ranges::find(all, line) != all.end();
    }
    bool has_title(const std::string& title) const {
        return std::ranges::any_of(
            lines(), [&](const std::string& line) { return line.starts_with(title + '\t'); });
    }
};

TEST_F(KeyboardShortcutsReferenceTest, TheItemIsEnabledAndShowsItsKey) {
    create_window();
    QAction* item = menu_action("workbench.action.keybindingsReference");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    EXPECT_TRUE(item->text().endsWith("\tCtrl+K Ctrl+R")) << item->text().toStdString();
}

TEST_F(KeyboardShortcutsReferenceTest, TheItemOpensAnUntitledDocumentWithTheBoundCommands) {
    create_window();
    const std::size_t before = window_->open_document_count();
    menu_action("workbench.action.keybindingsReference")->trigger();
    EXPECT_EQ(window_->open_document_count(), before + 1);
    EXPECT_EQ(window_->current_uri().scheme, "untitled");
    const auto all = lines();
    ASSERT_GE(all.size(), 3U);
    EXPECT_EQ(all[0], "Keyboard Shortcuts Reference");
    EXPECT_EQ(all[1], "");
    EXPECT_TRUE(has_line("Save\tCtrl+S"));
    EXPECT_TRUE(has_line("Keyboard Shortcuts Reference\tCtrl+K Ctrl+R"));
    EXPECT_FALSE(has_title("View License"));
}

TEST_F(KeyboardShortcutsReferenceTest, TheDocumentIsOrdinaryAndAsksToBeSavedOnceEdited) {
    create_window();
    window_->commands().execute("workbench.action.keybindingsReference");
    const auto document = window_->current_document();
    EXPECT_FALSE(document->is_dirty());
    type("x");
    EXPECT_TRUE(document->is_dirty());
    EXPECT_TRUE(current_text().starts_with("xKeyboard Shortcuts Reference"));
}

TEST_F(KeyboardShortcutsReferenceTest, AUserBindingIsListedAndARemovedOneIsNot) {
    write("config/keybindings.json",
          R"j([{"key": "f9", "command": "workbench.action.files.save"},
               {"key": "ctrl+s", "command": "-workbench.action.files.save"},
               {"key": "ctrl+shift+n", "command": "-workbench.action.newWindow"}])j");
    create_window();
    window_->commands().execute("workbench.action.keybindingsReference");
    EXPECT_TRUE(has_line("Save\tF9")) << current_text();
    EXPECT_FALSE(has_line("Save\tCtrl+S"));
    EXPECT_FALSE(has_title("New Window")) << current_text();
}

TEST_F(KeyboardShortcutsReferenceTest, EachRunOpensAnotherDocument) {
    create_window();
    const std::size_t before = window_->open_document_count();
    window_->commands().execute("workbench.action.keybindingsReference");
    const core::Uri first = window_->current_uri();
    const std::string first_text = current_text();
    window_->commands().execute("workbench.action.keybindingsReference");
    EXPECT_EQ(window_->open_document_count(), before + 2);
    EXPECT_NE(window_->current_uri(), first);
    EXPECT_EQ(current_text(), first_text);
}

TEST_F(KeyboardShortcutsReferenceTest, TheKeyOpensItInAShownWindow) {
    create_active_window();
    const std::size_t before = window_->open_document_count();
    QTest::keyClick(window_->view(), Qt::Key_K, Qt::ControlModifier);
    QTest::keyClick(window_->view(), Qt::Key_R, Qt::ControlModifier);
    EXPECT_EQ(window_->open_document_count(), before + 1);
    EXPECT_TRUE(current_text().starts_with("Keyboard Shortcuts Reference\n\n"));
}

class ZoomTest : public MainWindowKeysTest {
protected:
    void start_with(const std::string& settings) {
        settings_file_ = write("settings.json", settings);
        create_active_window();
    }
    std::string settings_text() const {
        return *platform::read_file(settings_file_);
    }
    int font_pixels() const {
        return window_->view()->font().pixelSize();
    }
    static int scaled(int size, double level) {
        return static_cast<int>(std::lround(size * std::pow(1.2, level)));
    }
    void run(const char* id) {
        QAction* item = menu_action(id);
        ASSERT_NE(item, nullptr) << id;
        ASSERT_TRUE(item->isEnabled()) << id;
        item->trigger();
    }
};

TEST_F(ZoomTest, TheThreeItemsAreEnabledAndShowVsCodesKeys) {
    create_window();
    const std::pair<const char*, const char*> items[] = {{"workbench.action.zoomIn", "Ctrl+="},
                                                         {"workbench.action.zoomOut", "Ctrl+-"},
                                                         {"workbench.action.zoomReset", "Ctrl+"}};
    for (const auto& [id, key] : items) {
        QAction* item = menu_action(id);
        ASSERT_NE(item, nullptr) << id;
        EXPECT_TRUE(item->isEnabled()) << id;
        EXPECT_TRUE(item->text().contains(QLatin1Char('\t') + QString(key)))
            << item->text().toStdString();
    }
}

TEST_F(ZoomTest, TheEditorFontIsTheFontSizeScaledByTheLevel) {
    for (const double level : {-8.0, -2.0, 0.0, 3.0, 8.0}) {
        window_.reset();
        start_with(R"j({"editor.fontSize": 20, "window.zoomLevel": )j" + std::to_string(level) +
                   "}");
        EXPECT_EQ(font_pixels(), scaled(20, level)) << level;
        EXPECT_EQ(window_->zoom().level(), level);
    }
}

TEST_F(ZoomTest, EveryEditorViewFollowsTheLevel) {
    start_with(R"j({"editor.fontSize": 20})j");
    window_->commands().execute("workbench.action.splitEditor");
    window_->commands().execute("workbench.action.zoomIn");
    const auto groups = window_->editor_area()->groups();
    ASSERT_EQ(groups.size(), 2U);
    for (auto* group : groups) {
        EXPECT_EQ(group->view()->font().pixelSize(), 24);
    }
    window_->commands().execute("workbench.action.splitEditorDown");
    EXPECT_EQ(window_->editor_area()->groups().back()->view()->font().pixelSize(), 24);
}

TEST_F(ZoomTest, TheCommandsStepOneLevelAndStopAtTheEndsOfTheRange) {
    start_with("{}");
    for (int level = 1; level <= 8; ++level) {
        window_->commands().execute("workbench.action.zoomIn");
        EXPECT_EQ(window_->zoom().level(), level);
    }
    const std::string at_top = settings_text();
    window_->commands().execute("workbench.action.zoomIn");
    EXPECT_EQ(window_->zoom().level(), 8);
    EXPECT_EQ(settings_text(), at_top);
    EXPECT_NE(at_top.find("\"window.zoomLevel\": 8"), std::string::npos) << at_top;

    for (int level = 7; level >= -8; --level) {
        window_->commands().execute("workbench.action.zoomOut");
        EXPECT_EQ(window_->zoom().level(), level);
    }
    const std::string at_bottom = settings_text();
    window_->commands().execute("workbench.action.zoomOut");
    EXPECT_EQ(window_->zoom().level(), -8);
    EXPECT_EQ(settings_text(), at_bottom);
    EXPECT_NE(at_bottom.find("\"window.zoomLevel\": -8"), std::string::npos) << at_bottom;
}

TEST_F(ZoomTest, ResetWritesZero) {
    start_with(R"j({"window.zoomLevel": 5})j");
    ASSERT_EQ(window_->zoom().level(), 5);
    window_->commands().execute("workbench.action.zoomReset");
    EXPECT_EQ(window_->zoom().level(), 0);
    EXPECT_EQ(settings_text(), R"j({"window.zoomLevel": 0})j");
}

TEST_F(ZoomTest, AFractionalLevelIsRoundedBeforeTheStep) {
    start_with(R"j({"window.zoomLevel": 1.5})j");
    window_->commands().execute("workbench.action.zoomIn");
    EXPECT_EQ(window_->zoom().level(), 3);
    window_.reset();
    start_with(R"j({"window.zoomLevel": 1.5})j");
    window_->commands().execute("workbench.action.zoomOut");
    EXPECT_EQ(window_->zoom().level(), 1);
    window_.reset();
    start_with(R"j({"window.zoomLevel": -0.5})j");
    window_->commands().execute("workbench.action.zoomIn");
    EXPECT_EQ(window_->zoom().level(), 1) << "-0.5 rounds to 0, as Math.round does";
}

TEST_F(ZoomTest, TheItemsRunTheCommands) {
    start_with(R"j({"editor.fontSize": 20})j");
    run("workbench.action.zoomIn");
    run("workbench.action.zoomIn");
    EXPECT_EQ(font_pixels(), scaled(20, 2));
    run("workbench.action.zoomOut");
    EXPECT_EQ(font_pixels(), scaled(20, 1));
    run("workbench.action.zoomReset");
    EXPECT_EQ(font_pixels(), 20);
}

TEST_F(ZoomTest, TheKeysOfVsCodeZoomTheEditor) {
    start_with(R"j({"editor.fontSize": 20})j");
    const auto key = [&](Qt::Key code, Qt::KeyboardModifiers modifiers) {
        QTest::keyClick(window_->view(), code, modifiers);
    };
    key(Qt::Key_Equal, Qt::ControlModifier);
    EXPECT_EQ(window_->zoom().level(), 1);
    key(Qt::Key_Plus, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(window_->zoom().level(), 2);
    key(Qt::Key_Plus, Qt::ControlModifier | Qt::KeypadModifier);
    EXPECT_EQ(window_->zoom().level(), 3);
    key(Qt::Key_Minus, Qt::ControlModifier);
    EXPECT_EQ(window_->zoom().level(), 2);
    key(Qt::Key_Minus, Qt::ControlModifier | Qt::KeypadModifier);
    EXPECT_EQ(window_->zoom().level(), 1);
    key(Qt::Key_Plus, Qt::ControlModifier);
    key(Qt::Key_0, Qt::ControlModifier | Qt::KeypadModifier);
    EXPECT_EQ(window_->zoom().level(), 0);
    EXPECT_EQ(font_pixels(), 20);
    EXPECT_EQ(current_text(), "") << "no key typed a character";
}

TEST_F(ZoomTest, TheLevelIsKeptInTheSettingsFileAndReadAtTheNextStart) {
    start_with(R"j({"editor.fontSize": 20})j");
    window_->commands().execute("workbench.action.zoomIn");
    window_->commands().execute("workbench.action.zoomIn");
    window_.reset();
    ASSERT_NE(settings_text().find("\"window.zoomLevel\": 2"), std::string::npos)
        << settings_text();
    create_active_window();
    EXPECT_EQ(window_->zoom().level(), 2);
    EXPECT_EQ(font_pixels(), scaled(20, 2));
}

TEST_F(ZoomTest, ASettingsFileEditedByHandZoomsTheEditor) {
    start_with(R"j({"editor.fontSize": 20})j");
    ASSERT_EQ(font_pixels(), 20);
    write("settings.json", R"j({"editor.fontSize": 20, "window.zoomLevel": 3})j");
    ASSERT_TRUE(wait_until([&] { return font_pixels() != 20; }));
    EXPECT_EQ(font_pixels(), scaled(20, 3));
    EXPECT_EQ(window_->zoom().level(), 3);
    write("settings.json", R"j({"editor.fontSize": 20})j");
    ASSERT_TRUE(wait_until([&] { return font_pixels() == 20; }));
    EXPECT_EQ(window_->zoom().level(), 0);
}

TEST_F(ZoomTest, TheFirstVisibleLineStaysInViewWhenTheFontChanges) {
    start_with(R"j({"editor.fontSize": 14})j");
    std::string text;
    for (int line = 0; line < 300; ++line) {
        text += "line " + std::to_string(line) + "\n";
    }
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("long.txt", text).string())));
    auto* view = window_->view();
    view->verticalScrollBar()->setValue(60 * view->line_height());
    ASSERT_EQ(view->verticalScrollBar()->value() / view->line_height(), 60);
    window_->commands().execute("workbench.action.zoomIn");
    window_->commands().execute("workbench.action.zoomIn");
    EXPECT_GT(view->line_height(), 14);
    EXPECT_EQ(view->verticalScrollBar()->value() / view->line_height(), 60);
    window_->commands().execute("workbench.action.zoomReset");
    EXPECT_EQ(view->verticalScrollBar()->value() / view->line_height(), 60);
}

TEST_F(ZoomTest, TheLineHeightAndTheCharacterWidthFollowTheFont) {
    start_with(R"j({"editor.fontSize": 14})j");
    const int line_height = window_->view()->line_height();
    const int char_width = window_->view()->char_width();
    window_->commands().execute("workbench.action.zoomIn");
    window_->commands().execute("workbench.action.zoomIn");
    window_->commands().execute("workbench.action.zoomIn");
    EXPECT_GT(window_->view()->line_height(), line_height);
    EXPECT_GT(window_->view()->char_width(), char_width);
}

class ZoomChromeTest : public ZoomTest {
protected:
    void start_shown_with(const std::string& settings) {
        start_with(settings);
        window_->resize(1100, 800);
        window_->show();
        QApplication::processEvents();
    }
};

TEST_F(ZoomChromeTest, TheBarsOfTheWindowAreTheSizesAtLevelZeroScaledAndNothingOverlaps) {
    for (const double level : {-2.0, 0.0, 3.0}) {
        window_.reset();
        start_shown_with(R"j({"window.zoomLevel": )j" + std::to_string(level) + "}");
        SCOPED_TRACE(level);
        const ui::Zoom& zoom = window_->zoom();
        EXPECT_EQ(window_->status_bar().height(), zoom.scaled(ui::StatusBar::height_pixels));
        auto* group = window_->editor_area()->groups().front();
        EXPECT_EQ(group->tabs()->height(), zoom.scaled(ui::TabStrip::height_pixels));
        EXPECT_EQ(group->tabs()->font().pixelSize(), zoom.scaled(ui::TabStrip::font_pixels));
        EXPECT_EQ(group->view()->geometry().top(), group->tabs()->geometry().bottom() + 1);
        const QRect editor_area(window_->editor_area()->mapTo(window_.get(), QPoint(0, 0)),
                                window_->editor_area()->size());
        const QRect status(window_->status_bar().mapTo(window_.get(), QPoint(0, 0)),
                           window_->status_bar().size());
        EXPECT_LE(editor_area.bottom(), status.top() - 1);
        EXPECT_EQ(status.bottom() + 1, window_->height());

        window_->workbench()->set_visible(ui::Part::activity_bar, true);
        QApplication::processEvents();
        EXPECT_EQ(window_->workbench()->size(ui::Part::activity_bar),
                  zoom.scaled(ui::Workbench::activity_bar_width));
        const auto* activity_bar = window_->findChild<ui::ActivityBar*>();
        ASSERT_NE(activity_bar, nullptr);
        const QToolButton* explorer = activity_bar->button("workbench.view.explorer");
        ASSERT_NE(explorer, nullptr);
        EXPECT_EQ(explorer->width(), zoom.scaled(ui::ActivityBar::button_size));
    }
}

TEST_F(ZoomChromeTest, TheLayoutFollowsAChangeOfTheLevelWithoutRecreatingAnyPart) {
    start_shown_with("{}");
    ui::StatusBar* status = &window_->status_bar();
    ui::TabStrip* tabs = window_->editor_area()->groups().front()->tabs();
    const int strip_before = tabs->height();
    const int editor_top_before = window_->view()->mapTo(window_.get(), QPoint(0, 0)).y();
    const int status_top_before = status->mapTo(window_.get(), QPoint(0, 0)).y();
    window_->commands().execute("workbench.action.zoomIn");
    window_->commands().execute("workbench.action.zoomIn");
    QApplication::processEvents();
    EXPECT_EQ(&window_->status_bar(), status);
    EXPECT_EQ(window_->editor_area()->groups().front()->tabs(), tabs);
    EXPECT_EQ(tabs->height(), window_->zoom().scaled(ui::TabStrip::height_pixels));
    EXPECT_GT(tabs->height(), strip_before);
    EXPECT_GT(window_->view()->mapTo(window_.get(), QPoint(0, 0)).y(), editor_top_before);
    EXPECT_LT(status->mapTo(window_.get(), QPoint(0, 0)).y(), status_top_before);
    window_->commands().execute("workbench.action.zoomReset");
    QApplication::processEvents();
    EXPECT_EQ(tabs->height(), strip_before);
    EXPECT_EQ(window_->view()->mapTo(window_.get(), QPoint(0, 0)).y(), editor_top_before);
}

TEST_F(ZoomChromeTest, AGroupMadeAtAHigherLevelStartsWithTheZoomedStrip) {
    start_shown_with(R"j({"window.zoomLevel": 3})j");
    window_->commands().execute("workbench.action.splitEditor");
    for (auto* group : window_->editor_area()->groups()) {
        EXPECT_EQ(group->tabs()->height(), window_->zoom().scaled(ui::TabStrip::height_pixels));
    }
}

TEST_F(ZoomChromeTest, TheTitleBarOfAFramelessWindowFollowsTheZoom) {
    custom_title_bar_ = true;
    for (const double level : {-2.0, 0.0, 3.0}) {
        window_.reset();
        start_shown_with(R"j({"window.zoomLevel": )j" + std::to_string(level) + "}");
        SCOPED_TRACE(level);
        ASSERT_TRUE(window_->has_custom_title_bar());
        EXPECT_EQ(window_->title_bar()->height(), window_->zoom().scaled(ui::TitleBar::bar_height));
        EXPECT_EQ(window_->menu_bar()->height(), window_->title_bar()->height());
    }
}

class ZoomWholeWindowTest : public ZoomChromeTest {
protected:
    void show_every_part() {
        window_->workbench()->set_visible(ui::Part::activity_bar, true);
        window_->workbench()->set_visible(ui::Part::sidebar, true);
        window_->workbench()->set_visible(ui::Part::panel, true);
        QApplication::processEvents();
    }
    void save_screenshot(const char* name) {
        if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
            window_->grab().save(QString::fromUtf8(directory) + "/" + name);
        }
    }
};

TEST_F(ZoomWholeWindowTest, TheWindowAtTheEndsOfTheRangeLaysOutWithoutOverlapOrPartsWiderThanIt) {
    for (const double level : {-8.0, -2.0, 3.0, 8.0}) {
        window_.reset();
        start_shown_with(R"j({"window.zoomLevel": )j" + std::to_string(level) + "}");
        show_every_part();
        SCOPED_TRACE(level);
        ui::Workbench* workbench = window_->workbench();
        const auto rect_of = [&](QWidget* widget) {
            return QRect(widget->mapTo(window_.get(), QPoint(0, 0)), widget->size());
        };
        const QRect activity = rect_of(workbench->activity_bar());
        const QRect sidebar = rect_of(workbench->sidebar());
        const QRect panel = rect_of(workbench->panel());
        const QRect editor = rect_of(window_->editor_area());
        const QRect status = rect_of(&window_->status_bar());
        for (const QRect& part : {activity, sidebar, panel, editor, status}) {
            EXPECT_GE(part.left(), 0);
            if (part.right() > window_->width() - 1) {
                ADD_FAILURE() << "a part reaches to " << part.right() << " in a window of "
                              << window_->width() << ": activity " << activity.right()
                              << ", sidebar " << sidebar.right() << ", panel " << panel.right()
                              << ", editor " << editor.right() << ", status " << status.right();
            }
            EXPECT_LE(part.right(), window_->width() - 1);
            EXPECT_LE(part.bottom(), window_->height() - 1);
        }
        EXPECT_FALSE(activity.intersects(sidebar));
        EXPECT_FALSE(sidebar.intersects(editor));
        EXPECT_FALSE(sidebar.intersects(panel));
        EXPECT_FALSE(panel.intersects(editor));
        EXPECT_FALSE(editor.intersects(status));
        EXPECT_FALSE(panel.intersects(status));
        EXPECT_GE(editor.width(),
                  std::min(window_->zoom().scaled(ui::Workbench::editor_minimum_width),
                           (window_->width() - activity.width()) * 2 / 5))
            << "the editor keeps its minimum, or a share of the room that is left";
        save_screenshot(
            ("zoom-window-" + std::to_string(static_cast<int>(level)) + ".png").c_str());
    }
}

TEST_F(ZoomWholeWindowTest, TheExplorerAndThePicksOfTheWindowFollowTheLevel) {
    start_shown_with(R"j({"window.zoomLevel": 3})j");
    show_every_part();
    auto* explorer = window_->findChild<ui::ExplorerView*>();
    ASSERT_NE(explorer, nullptr);
    EXPECT_EQ(explorer->tree()->indentation(), window_->zoom().scaled(8));
    EXPECT_EQ(window_->command_palette()->row_size(),
              window_->zoom().scaled(ui::QuickPick::row_height));
    EXPECT_EQ(window_->command_palette()->row_size(),
              window_->zoom().scaled(ui::QuickPick::row_height));
    window_->commands().execute("workbench.action.zoomReset");
    EXPECT_EQ(explorer->tree()->indentation(), 8);
    EXPECT_EQ(window_->command_palette()->row_size(), ui::QuickPick::row_height);
}

TEST_F(ZoomWholeWindowTest, TheFindBarTheSplitAreaAndTheNativeMenuBarFollowTheLevel) {
    start_shown_with(R"j({"window.zoomLevel": 3})j");
    window_->commands().execute("workbench.action.splitEditor");
    QApplication::processEvents();
    ASSERT_NE(window_->editor_area()->root_splitter(), nullptr);
    const QSplitterHandle* sash = window_->editor_area()->root_splitter()->handle(1);
    EXPECT_EQ(sash->width(), 1 + 2 * (window_->zoom().scaled(ui::Splitter::sash_width) / 2));
    for (auto* group : window_->editor_area()->groups()) {
        EXPECT_EQ(group->find_bar()->find_box()->height(),
                  window_->zoom().scaled(ui::FindBar::field_height));
    }
    EXPECT_EQ(window_->menu_bar()->font().pixelSize(),
              window_->zoom().scaled(QFontInfo(QApplication::font("QMenu")).pixelSize()));
}

TEST_F(ZoomWholeWindowTest, TheEditorsScrollBarsAndPaddingFollowTheLevel) {
    start_shown_with("{}");
    for (const double level : {-2.0, 0.0, 3.0}) {
        window_->change_setting("window.zoomLevel", static_cast<int>(level), "Zoom");
        QApplication::processEvents();
        SCOPED_TRACE(level);
        EXPECT_EQ(window_->view()->verticalScrollBar()->width(),
                  window_->zoom().scaled(ui::ScrollBar::editor_vertical_width));
        EXPECT_EQ(window_->view()->horizontalScrollBar()->height(),
                  window_->zoom().scaled(ui::ScrollBar::editor_horizontal_height));
        EXPECT_EQ(window_->view()->text_padding(), window_->zoom().scaled(6));
        EXPECT_EQ(window_->view()->gutter_padding(), window_->zoom().scaled(8));
    }
}

TEST_F(ZoomWholeWindowTest, TheCommandPaletteAndAMenuHaveItemsOfTheScaledHeightAtLevelThree) {
    custom_title_bar_ = true;
    start_shown_with(R"j({"window.zoomLevel": 3})j");
    window_->commands().execute("workbench.action.showCommands");
    QApplication::processEvents();
    ui::QuickPick* palette = window_->command_palette();
    ASSERT_NE(palette, nullptr);
    ASSERT_TRUE(palette->isVisible());
    EXPECT_EQ(palette->row_size(), window_->zoom().scaled(ui::QuickPick::row_height));
    EXPECT_EQ(palette->list()->sizeHintForRow(0),
              window_->zoom().scaled(ui::QuickPick::row_height));
    save_screenshot("zoom-palette-3.png");
    palette->close();

    QMenu* file = window_->menu_bar()->actions().front()->menu();
    ASSERT_NE(file, nullptr);
    file->popup(window_->mapToGlobal(QPoint(40, 60)));
    QApplication::processEvents();
    const auto actions = file->actions();
    const auto first =
        std::ranges::find_if(actions, [](const QAction* action) { return !action->isSeparator(); });
    ASSERT_NE(first, actions.end());
    EXPECT_GE(file->actionGeometry(*first).height(),
              window_->zoom().scaled(ui::MenuStyle::item_height));
    EXPECT_EQ(file->font().pixelSize(),
              window_->zoom().scaled(QFontInfo(QApplication::font("QMenu")).pixelSize()));
    file->close();
}

// The file operations of the explorer, with the trash and the question replaced.
class ExplorerOperationsWindowTest : public ExplorerWindowTest {
protected:
    void SetUp() override {
        ExplorerWindowTest::SetUp();
        ui::ExplorerActions actions;
        actions.move_to_trash = [this](const std::filesystem::path& path) {
            trashed_.push_back(path);
            std::filesystem::remove_all(path);
            return true;
        };
        actions.confirm = [this](QWidget*, const QString& message, const QString&, const QString&) {
            questions_.push_back(message);
            return true;
        };
        actions.confirm_move = [this](QWidget*, const QString& message, const QString&) {
            move_questions_.push_back(message);
            return move_answer_;
        };
        explorer_actions_ = actions;
    }

    // Opens the project and shows its explorer; null when the test has to skip.
    ui::ExplorerView* start(bool with_host = false) {
        open_project();
        create_window(with_host);
        if (!window_) {
            return nullptr;
        }
        return show_explorer();
    }

    std::filesystem::path project() const {
        return scratch_ / "project";
    }

    void select(ui::ExplorerView* explorer, const std::filesystem::path& path) {
        const QModelIndex row = explorer->model()->index_of(path);
        ASSERT_TRUE(row.isValid()) << path;
        explorer->tree()->setCurrentIndex(row);
        explorer->tree()->setFocus();
        ASSERT_TRUE(explorer->tree()->hasFocus());
    }

    // Names the new or renamed item in the field that is open.
    void name(ui::ExplorerView* explorer, const QString& text) {
        ASSERT_TRUE(explorer->is_editing());
        explorer->name_editor()->setText(text);
        QTest::keyClick(explorer->name_editor(), Qt::Key_Return);
        QApplication::processEvents();
    }

    std::vector<std::filesystem::path> trashed_;
    std::vector<QString> questions_;
    std::vector<QString> move_questions_;
    ui::MoveAnswer move_answer_{.move = true};
};

TEST_F(ExplorerOperationsWindowTest, TheFileCommandsHaveVsCodesIdsAndTitles) {
    if (!start()) {
        return;
    }
    const std::pair<const char*, const char*> commands[] = {
        {"explorer.newFile", "New File..."},  {"explorer.newFolder", "New Folder..."},
        {"renameFile", "Rename..."},          {"moveFileToTrash", "Delete"},
        {"deleteFile", "Delete Permanently"},
    };
    for (const auto& [id, title] : commands) {
        const auto* command = window_->commands().find(id);
        ASSERT_NE(command, nullptr) << id;
        EXPECT_EQ(command->title, title) << id;
    }
    EXPECT_NE(window_->commands().find("revealFileInOS"), nullptr);
}

TEST_F(ExplorerOperationsWindowTest, TheKeysRenameAndDeleteTheItemOfTheExplorerThatHasTheFocus) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    select(explorer, project() / "a.txt");
    QTest::keyClick(explorer->tree(), Qt::Key_F2);
    QApplication::processEvents();
    EXPECT_TRUE(explorer->is_editing());
    // In the field the keys are the field's: Delete edits the text and asks nothing.
    QTest::keyClick(explorer->name_editor(), Qt::Key_Delete);
    EXPECT_TRUE(questions_.empty());
    QTest::keyClick(explorer->name_editor(), Qt::Key_Escape);
    QApplication::processEvents();
    EXPECT_FALSE(explorer->is_editing());
    EXPECT_TRUE(explorer->tree()->hasFocus());

    QTest::keyClick(explorer->tree(), Qt::Key_Delete);
    ASSERT_EQ(questions_.size(), 1u);
    EXPECT_EQ(questions_[0], "Are you sure you want to delete 'a.txt'?");
    EXPECT_EQ(trashed_, (std::vector<std::filesystem::path>{project() / "a.txt"}));

    select(explorer, project() / "src");
    QTest::keyClick(explorer->tree(), Qt::Key_Delete, Qt::ShiftModifier);
    ASSERT_EQ(questions_.size(), 2u);
    EXPECT_EQ(questions_[1], "Are you sure you want to permanently delete 'src' and its contents?");
    EXPECT_FALSE(std::filesystem::exists(project() / "src"));
    EXPECT_EQ(trashed_.size(), 1u);
}

TEST_F(ExplorerOperationsWindowTest, TheKeysOfTheExplorerDoNothingWhileTheEditorHasTheFocus) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    select(explorer, project() / "a.txt");
    window_->view()->setFocus();
    QTest::keyClick(window_->view(), Qt::Key_F2);
    QTest::keyClick(window_->view(), Qt::Key_Delete);
    QTest::keyClick(window_->view(), Qt::Key_Delete, Qt::ShiftModifier);
    EXPECT_FALSE(explorer->is_editing());
    EXPECT_TRUE(questions_.empty());
    EXPECT_TRUE(std::filesystem::exists(project() / "a.txt"));
}

TEST_F(ExplorerOperationsWindowTest, NewFileFromTheCommandShowsTheExplorerCreatesAndOpensTheFile) {
    open_project();
    create_window();
    if (!window_) {
        return;
    }
    window_->sidebar()->activate("workbench.view.explorer");
    window_->commands().execute("workbench.action.toggleSidebarVisibility");
    ASSERT_FALSE(window_->workbench()->is_visible(ui::Part::sidebar));

    window_->commands().execute("explorer.newFile");
    QApplication::processEvents();
    auto* explorer = qobject_cast<ui::ExplorerView*>(
        window_->sidebar()->container_widget("workbench.view.explorer"));
    ASSERT_NE(explorer, nullptr);
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::sidebar));
    ASSERT_TRUE(wait_until([&] { return explorer->is_editing(); }));
    name(explorer, "fresh.txt");
    EXPECT_TRUE(std::filesystem::exists(project() / "fresh.txt"));
    EXPECT_EQ(window_->windowTitle().left(9), "fresh.txt");
    EXPECT_EQ(window_->current_document()->text().to_string(), "");
}

TEST_F(ExplorerOperationsWindowTest, NewFolderFromTheCommandCreatesTheFolderAndOpensNothing) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    const int tabs = window_->tab_strip()->count();
    select(explorer, project() / "src");
    window_->commands().execute("explorer.newFolder");
    ASSERT_TRUE(wait_until([&] { return explorer->is_editing(); }));
    name(explorer, "inner");
    EXPECT_TRUE(std::filesystem::is_directory(project() / "src" / "inner"));
    EXPECT_EQ(window_->tab_strip()->count(), tabs);
}

TEST_F(ExplorerOperationsWindowTest, ARenamedFileKeepsItsTabItsChangesAndItsHistory) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    const auto a = project() / "a.txt";
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    type("!");
    ASSERT_TRUE(window_->tab_strip()->tab(1).dirty);

    select(explorer, a);
    window_->commands().execute("renameFile");
    name(explorer, "b.txt");
    EXPECT_FALSE(std::filesystem::exists(a));
    EXPECT_EQ(window_->tab_strip()->count(), 2);
    EXPECT_EQ(window_->tab_strip()->tab(1).title, "b.txt");
    EXPECT_TRUE(window_->tab_strip()->tab(1).dirty);
    EXPECT_EQ(current_text(), "!alpha");
    window_->commands().execute("undo");
    EXPECT_EQ(current_text(), "alpha");
    type("?");
    window_->commands().execute("workbench.action.files.save");
    EXPECT_EQ(*platform::read_file(project() / "b.txt"), "?alpha");
}

TEST_F(ExplorerOperationsWindowTest, ARenamedFolderRenamesTheTabsOfTheFilesBelowIt) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    const auto main = project() / "src" / "main.cpp";
    ASSERT_TRUE(window_->open_file(QString::fromStdString(main.string())));
    select(explorer, project() / "src");
    explorer->rename_selected();
    name(explorer, "lib");
    EXPECT_TRUE(std::filesystem::exists(project() / "lib" / "main.cpp"));
    EXPECT_EQ(window_->tab_strip()->count(), 2);
    EXPECT_TRUE(window_->tab_strip()->tab(1).tooltip.contains("lib"));
    EXPECT_EQ(current_text(), "int main;");
}

TEST_F(ExplorerOperationsWindowTest, ADeletedFileClosesItsCleanTabAndKeepsADirtyOne) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    const auto a = project() / "a.txt";
    const auto main = project() / "src" / "main.cpp";
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(main.string())));
    type("!");
    ASSERT_EQ(window_->tab_strip()->count(), 3);

    select(explorer, a);
    window_->commands().execute("moveFileToTrash");
    EXPECT_EQ(window_->tab_strip()->count(), 2);

    explorer->tree()->expand(explorer->model()->index_of(project() / "src"));
    ASSERT_TRUE(wait_until([&] { return explorer->model()->index_of(main).isValid(); }));
    select(explorer, main);
    window_->commands().execute("moveFileToTrash");
    EXPECT_FALSE(std::filesystem::exists(main));
    EXPECT_EQ(window_->tab_strip()->count(), 2);
    EXPECT_EQ(window_->tab_strip()->tab(1).title, "main.cpp");
    EXPECT_TRUE(window_->tab_strip()->tab(1).dirty);
    window_->commands().execute("workbench.action.files.save");
    EXPECT_EQ(*platform::read_file(main), "!int main;");
}

TEST_F(ExplorerOperationsWindowTest, ExtensionsSeeTheRenamesAndDeletesOfTheExplorer) {
    auto* explorer = start(true);
    if (!explorer) {
        return;
    }
    const auto a = project() / "a.txt";
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    ASSERT_TRUE(extension_has_document(core::Uri::file(a)));

    select(explorer, a);
    explorer->rename_selected();
    name(explorer, "b.txt");
    const auto b = project() / "b.txt";
    EXPECT_TRUE(wait_until([&] { return extension_has_document(core::Uri::file(b)); }));
    EXPECT_FALSE(extension_has_document(core::Uri::file(a)));
    EXPECT_EQ(run("anvil.docs.active")["uri"], core::Uri::file(b).to_string());

    select(explorer, b);
    window_->commands().execute("moveFileToTrash");
    EXPECT_FALSE(extension_has_document(core::Uri::file(b)));
}

TEST_F(ExplorerOperationsWindowTest, TheContextMenuOffersTheCommandsThatFitTheRow) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    const auto commands = [](QMenu& menu) {
        std::vector<std::string> ids;
        for (QAction* action : menu.actions()) {
            if (!action->isSeparator()) {
                ids.push_back(action->data().toString().toStdString());
            }
        }
        return ids;
    };
    select(explorer, project() / "a.txt");
    EXPECT_EQ(commands(*window_->explorer_context_menu()),
              (std::vector<std::string>{"revealFileInOS", "renameFile", "moveFileToTrash"}));
    select(explorer, project() / "src");
    EXPECT_EQ(commands(*window_->explorer_context_menu()),
              (std::vector<std::string>{"explorer.newFile", "explorer.newFolder", "revealFileInOS",
                                        "renameFile", "moveFileToTrash"}));
    explorer->tree()->clearSelection();
    explorer->tree()->setCurrentIndex(QModelIndex());
    EXPECT_EQ(
        commands(*window_->explorer_context_menu()),
        (std::vector<std::string>{"explorer.newFile", "explorer.newFolder", "revealFileInOS"}));
}

TEST_F(ExplorerOperationsWindowTest, TheContextMenuShowsTheKeysOfItsCommands) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    select(explorer, project() / "a.txt");
    const auto menu = window_->explorer_context_menu();
    QString rename;
    for (QAction* action : menu->actions()) {
        if (action->data().toString() == "renameFile") {
            rename = action->text();
        }
    }
    EXPECT_TRUE(rename.contains("F2")) << rename.toStdString();
}

TEST_F(ExplorerOperationsWindowTest, TheContextMenuRunsTheCommandsOfTheRowThatWasSelected) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    select(explorer, project() / "a.txt");
    const auto menu = window_->explorer_context_menu();
    for (QAction* action : menu->actions()) {
        if (action->data().toString() == "moveFileToTrash") {
            action->trigger();
        }
    }
    EXPECT_FALSE(std::filesystem::exists(project() / "a.txt"));
}

TEST_F(ExplorerOperationsWindowTest, RevealOpensTheFolderOfTheSelectedRowOrOfTheActiveFile) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    select(explorer, project() / "a.txt");
    window_->commands().execute("revealFileInOS");
    ASSERT_EQ(opened_urls_.size(), 1u);
    EXPECT_EQ(opened_urls_[0], QUrl::fromLocalFile(QString::fromStdString(project().string())));

    const auto main = project() / "src" / "main.cpp";
    ASSERT_TRUE(window_->open_file(QString::fromStdString(main.string())));
    window_->view()->setFocus();
    window_->commands().execute("revealFileInOS");
    ASSERT_EQ(opened_urls_.size(), 2u);
    EXPECT_EQ(opened_urls_[1],
              QUrl::fromLocalFile(QString::fromStdString((project() / "src").string())));

    select(explorer, project() / "a.txt");
    const auto menu = window_->explorer_context_menu();
    for (QAction* action : menu->actions()) {
        if (action->data().toString() == "revealFileInOS") {
            action->trigger();
        }
    }
    EXPECT_EQ(opened_urls_.size(), 3u);
}

TEST_F(ExplorerOperationsWindowTest, AFolderThatCannotBeOpenedIsReportedInTheStatusBar) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    open_url_works_ = false;
    select(explorer, project() / "a.txt");
    window_->commands().execute("revealFileInOS");
    EXPECT_FALSE(window_->status_bar().message().isEmpty());
}

TEST_F(ExplorerOperationsWindowTest, TheDeleteSettingsAreRead) {
    settings_file_ = write("settings.json", R"j({"explorer.confirmDelete": false,
                                                  "files.enableTrash": false})j");
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    select(explorer, project() / "a.txt");
    window_->commands().execute("moveFileToTrash");
    EXPECT_TRUE(questions_.empty());
    EXPECT_TRUE(trashed_.empty());
    EXPECT_FALSE(std::filesystem::exists(project() / "a.txt"));
}

TEST_F(ExplorerOperationsWindowTest, AFailedOperationIsShownInTheStatusBar) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    explorer_actions_->move_to_trash = [](const std::filesystem::path&) { return false; };
    window_.reset();
    create_window();
    explorer = show_explorer();
    select(explorer, project() / "a.txt");
    window_->commands().execute("moveFileToTrash");
    EXPECT_TRUE(std::filesystem::exists(project() / "a.txt"));
    EXPECT_TRUE(window_->status_bar().message().contains("a.txt"));
}

// Drag and drop in the explorer, as the window's documents see it.
class ExplorerDragWindowTest : public ExplorerOperationsWindowTest {
protected:
    // Drags the row of `from` onto the row of `onto`, or onto the space below the rows without one.
    void drag(ui::ExplorerView* explorer, const std::filesystem::path& from,
              const std::optional<std::filesystem::path>& onto,
              Qt::KeyboardModifiers modifiers = {}) {
        QWidget* viewport = explorer->tree()->viewport();
        const auto center = [&](const std::filesystem::path& path) {
            const QRect rect = explorer->tree()->visualRect(explorer->model()->index_of(path));
            return QPoint(rect.left() + 10, rect.center().y());
        };
        const auto send = [&](QEvent::Type type, const QPoint& position, Qt::MouseButton button,
                              Qt::MouseButtons buttons) {
            QMouseEvent event(type, position, viewport->mapToGlobal(position), button, buttons,
                              modifiers);
            QApplication::sendEvent(viewport, &event);
        };
        const QPoint start = center(from);
        const QPoint end = onto ? center(*onto) : QPoint(40, viewport->height() - 3);
        send(QEvent::MouseButtonPress, start, Qt::LeftButton, Qt::LeftButton);
        send(QEvent::MouseMove, start + QPoint(QApplication::startDragDistance() + 1, 0),
             Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseMove, end, Qt::NoButton, Qt::LeftButton);
        send(QEvent::MouseButtonRelease, end, Qt::LeftButton, Qt::NoButton);
        QApplication::processEvents();
    }
};

TEST_F(ExplorerDragWindowTest, AMovedFileKeepsItsTabItsChangesAndItsHistory) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    const auto a = project() / "a.txt";
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    type("!");

    drag(explorer, a, project() / "src");
    const auto moved = project() / "src" / "a.txt";
    EXPECT_FALSE(std::filesystem::exists(a));
    EXPECT_TRUE(std::filesystem::exists(moved));
    EXPECT_EQ(window_->tab_strip()->count(), 2);
    EXPECT_TRUE(window_->tab_strip()->tab(1).tooltip.contains("src"));
    EXPECT_TRUE(window_->tab_strip()->tab(1).dirty);
    EXPECT_EQ(current_text(), "!alpha");
    window_->commands().execute("workbench.action.files.save");
    EXPECT_EQ(*platform::read_file(moved), "!alpha");
}

TEST_F(ExplorerDragWindowTest, ACopyLeavesTheDocumentsAlone) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    const auto a = project() / "a.txt";
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    type("!");
    drag(explorer, a, project() / "src", Qt::ControlModifier);
    EXPECT_TRUE(std::filesystem::exists(a));
    EXPECT_EQ(*platform::read_file(project() / "src" / "a.txt"), "alpha");
    EXPECT_EQ(window_->tab_strip()->count(), 2);
    EXPECT_FALSE(window_->tab_strip()->tab(1).tooltip.contains("src"));
    EXPECT_TRUE(window_->tab_strip()->tab(1).dirty);
}

TEST_F(ExplorerDragWindowTest, AReplacedFileClosesItsDocumentAndTheMovedOneTakesItsPlace) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    const auto a = project() / "a.txt";
    const auto target = project() / "src" / "a.txt";
    ASSERT_TRUE(platform::write_file(target, "old").has_value());
    ASSERT_TRUE(window_->open_file(QString::fromStdString(target.string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    type("!");
    ASSERT_EQ(window_->tab_strip()->count(), 3);

    drag(explorer, a, project() / "src");
    ASSERT_EQ(questions_.size(), 1u);
    EXPECT_EQ(window_->tab_strip()->count(), 2);
    EXPECT_TRUE(window_->tab_strip()->tab(1).tooltip.contains("src"));
    EXPECT_EQ(current_text(), "!alpha");
    window_->commands().execute("workbench.action.files.save");
    EXPECT_EQ(*platform::read_file(target), "!alpha");
}

TEST_F(ExplorerDragWindowTest, AMoveOntoADocumentWithUnsavedChangesIsRefused) {
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    const auto a = project() / "a.txt";
    const auto target = project() / "src" / "a.txt";
    ASSERT_TRUE(platform::write_file(target, "old").has_value());
    ASSERT_TRUE(window_->open_file(QString::fromStdString(target.string())));
    type("?");

    drag(explorer, a, project() / "src");
    EXPECT_TRUE(questions_.empty());
    EXPECT_TRUE(std::filesystem::exists(a));
    EXPECT_EQ(*platform::read_file(target), "old");
    EXPECT_EQ(current_text(), "?old");
    EXPECT_TRUE(window_->status_bar().message().contains("unsaved changes"));
}

TEST_F(ExplorerDragWindowTest, ExtensionsSeeADraggedDocumentUnderItsNewName) {
    auto* explorer = start(true);
    if (!explorer) {
        return;
    }
    const auto a = project() / "a.txt";
    ASSERT_TRUE(window_->open_file(QString::fromStdString(a.string())));
    ASSERT_TRUE(extension_has_document(core::Uri::file(a)));
    drag(explorer, a, project() / "src");
    const auto moved = core::Uri::file(project() / "src" / "a.txt");
    EXPECT_TRUE(wait_until([&] { return extension_has_document(moved); }));
    EXPECT_FALSE(extension_has_document(core::Uri::file(a)));
}

namespace {

class WindowStateTest : public MainWindowTest {
protected:
    void SetUp() override {
        MainWindowTest::SetUp();
        state_directory_ = scratch_ / "state";
        for (const char* name : {"first", "second"}) {
            std::filesystem::create_directories(scratch_ / name);
        }
    }

    core::Workspace folder(const std::string& name) const {
        return *core::Workspace::open(scratch_ / name);
    }
    // Closes the window as the user does, which writes its state.
    void close_window() {
        ASSERT_TRUE(window_->close());
        window_.reset();
    }
    nlohmann::json state_of(const std::filesystem::path& file) const {
        const auto text = platform::read_file(state_directory_ / file);
        return text ? nlohmann::json::parse(*text) : nlohmann::json::object();
    }
    nlohmann::json workspace_state(const std::string& name) const {
        return state_of(std::filesystem::path("workspaces") / (folder(name).id + ".json"));
    }
    void write_workspace_state(const std::string& name, const std::string& text) {
        std::filesystem::create_directories(scratch_ / name);
        std::filesystem::create_directories(state_directory_ / "workspaces");
        ASSERT_TRUE(platform::write_file(
                        state_directory_ / "workspaces" / (folder(name).id + ".json"), text)
                        .has_value());
    }
    bool sidebar_shown() const {
        return window_->workbench()->is_visible(ui::Part::sidebar);
    }
    bool panel_shown() const {
        return window_->workbench()->is_visible(ui::Part::panel);
    }
};

} // namespace

namespace {

class FindHistoryWindowTest : public WindowStateTest {
protected:
    void enter(const QString& find, const QString& replace, bool close_bar = true) {
        auto* bar = window_->find_bar();
        bar->open(true);
        bar->find_field()->setText(find);
        bar->replace_field()->setText(replace);
        if (close_bar) {
            bar->close_bar();
        }
    }

    QString previous(bool replace = false) {
        auto* bar = window_->find_bar();
        bar->open(true);
        QLineEdit* field = replace ? bar->replace_field() : bar->find_field();
        field->clear();
        QTest::keyClick(field, Qt::Key_Up);
        return field->text();
    }
};

} // namespace

TEST_F(FindHistoryWindowTest, BothHistoriesSurviveClosingWithTheBarOpenWithOrWithoutAFolder) {
    for (const bool with_folder : {false, true}) {
        workspace_ = with_folder ? std::optional(folder("first")) : std::nullopt;
        create_window();
        enter(QString::fromUtf8("café"), "replacement", false);
        close_window();
        create_window();
        EXPECT_EQ(previous(), QString::fromUtf8("café"));
        EXPECT_EQ(previous(true), "replacement");
        if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
            window_->grab().save(QString::fromUtf8(directory) + "/restored_find_history.png");
        }
        close_window();
    }
}

TEST_F(FindHistoryWindowTest, ChangingFoldersKeepsEachHistoryInItsOwnWorkspace) {
    create_window();
    enter("no folder", "no replacement");
    ASSERT_TRUE(window_->open_folder(scratch_ / "first"));
    EXPECT_EQ(previous(), "");
    EXPECT_EQ(previous(true), "");
    enter("first search", "first replacement", false);
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    EXPECT_EQ(previous(), "");
    EXPECT_EQ(previous(true), "");
    enter("second search", "second replacement");
    ASSERT_TRUE(window_->open_folder(scratch_ / "first"));
    EXPECT_EQ(previous(), "first search");
    EXPECT_EQ(previous(true), "first replacement");
    window_->close_folder();
    EXPECT_EQ(previous(), "no folder");
    EXPECT_EQ(previous(true), "no replacement");
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    EXPECT_EQ(previous(), "second search");
    EXPECT_EQ(previous(true), "second replacement");
}

TEST_F(FindHistoryWindowTest, NeverDisablesOnlyItsFieldAtStartupAndAfterSettingsChanges) {
    for (const bool replace : {false, true}) {
        const char* key = replace ? "editor.find.replaceHistory" : "editor.find.history";
        workspace_ = folder("first");
        write_workspace_state("first", R"({"find.history":["saved find"],
                                           "find.replaceHistory":["saved replacement"]})");
        settings_file_ = write("settings.json", nlohmann::json{{key, "never"}}.dump());
        create_window();
        EXPECT_EQ(previous(replace), "");
        EXPECT_EQ(previous(!replace), replace ? "saved find" : "saved replacement");
        enter("new find", "new replacement");
        EXPECT_EQ(previous(replace), "");
        EXPECT_EQ(previous(!replace), replace ? "new find" : "new replacement");
        window_->change_setting(key, "workspace");
        enter("enabled find", "enabled replacement");
        EXPECT_EQ(previous(replace), replace ? "enabled replacement" : "enabled find");
        window_->change_setting(key, "never");
        EXPECT_EQ(previous(replace), "");
        close_window();
        const auto saved = workspace_state("first");
        EXPECT_TRUE(saved.at(replace ? "find.replaceHistory" : "find.history").empty());
        create_window();
        EXPECT_EQ(previous(replace), "");
        window_->change_setting(key, "workspace");
        EXPECT_EQ(previous(replace), "");
        close_window();
    }
}

TEST_F(FindHistoryWindowTest, DamagedEntriesAreIgnoredAndOnlyTheNewestHundredAreKept) {
    nlohmann::json entries = nlohmann::json::array();
    for (int i = 0; i < 105; ++i) {
        entries.push_back(std::to_string(i));
        entries.push_back(i);
    }
    entries.push_back(nullptr);
    entries.push_back(nlohmann::json::object());
    entries.push_back("");
    workspace_ = folder("first");
    write_workspace_state(
        "first",
        nlohmann::json{{"find.history", entries}, {"find.replaceHistory", "invalid"}}.dump());
    create_window();
    EXPECT_EQ(previous(true), "");
    auto* bar = window_->find_bar();
    bar->find_field()->clear();
    for (int i = 104; i >= 5; --i) {
        QTest::keyClick(bar->find_field(), Qt::Key_Up);
        EXPECT_EQ(bar->find_field()->text(), QString::number(i));
    }
    QTest::keyClick(bar->find_field(), Qt::Key_Up);
    EXPECT_EQ(bar->find_field()->text(), "5");
    bar->find_field()->clear();
    bar->close_bar();
    close_window();
    EXPECT_EQ(workspace_state("first").at("find.history").size(), 100U);
}

TEST_F(FindHistoryWindowTest, ActingOnHistorySchedulesAWriteWithoutClosingTheWindow) {
    create_window();
    ASSERT_TRUE(wait_until([&] { return state_of("no-folder.json").contains("find.history"); }));
    enter("saved while running", "replacement");
    EXPECT_TRUE(wait_until([&] {
        const auto saved = state_of("no-folder.json");
        return saved.value("find.history", nlohmann::json::array()) ==
               nlohmann::json::array({"saved while running"});
    }));
}

TEST_F(FindHistoryWindowTest, SavingStatePreservesTheHistoryCursorAndUncommittedText) {
    create_window();
    enter("older", "old replacement");
    enter("newer", "new replacement");
    auto* bar = window_->find_bar();
    bar->open(true);
    bar->find_field()->setText("draft");
    QTest::keyClick(bar->find_field(), Qt::Key_Up);
    ASSERT_EQ(bar->find_field()->text(), "newer");
    QTest::keyClick(bar->find_field(), Qt::Key_Up);
    ASSERT_EQ(bar->find_field()->text(), "older");
    window_->resize(window_->width() + 10, window_->height());
    ASSERT_TRUE(wait_until([&] {
        const auto saved = state_of("no-folder.json");
        return saved.value("find.history", nlohmann::json::array()) ==
               nlohmann::json::array({"older", "newer"});
    }));
    QTest::keyClick(bar->find_field(), Qt::Key_Down);
    EXPECT_EQ(bar->find_field()->text(), "newer");
    QTest::keyClick(bar->find_field(), Qt::Key_Down);
    EXPECT_EQ(bar->find_field()->text(), "draft");
}

TEST_F(FindHistoryWindowTest, RestoredHistoryIsSharedWithNewEditorGroups) {
    create_window();
    enter("shared find", "shared replacement");
    close_window();
    create_window();
    ASSERT_TRUE(window_->commands().execute("workbench.action.splitEditorRight"));
    new_untitled();
    EXPECT_EQ(previous(), "shared find");
    EXPECT_EQ(previous(true), "shared replacement");
    enter("second group", "second replacement");
    ASSERT_TRUE(window_->commands().execute("workbench.action.focusPreviousGroup"));
    EXPECT_EQ(previous(), "second group");
    EXPECT_EQ(previous(true), "second replacement");
}

TEST_F(WindowStateTest, AWindowOpensAsTheLastOneWasClosed) {
    create_window();
    EXPECT_FALSE(sidebar_shown());
    window_->setGeometry(4, 30, 790, 500);
    window_->sidebar()->activate("workbench.view.explorer");
    window_->workbench()->set_size(ui::Part::sidebar, 230);
    window_->workbench()->set_panel_position(ui::PanelPosition::top);
    window_->workbench()->set_visible(ui::Part::panel, true);
    QApplication::processEvents();
    close_window();

    create_window();
    EXPECT_TRUE(sidebar_shown());
    EXPECT_TRUE(panel_shown());
    EXPECT_EQ(window_->workbench()->panel_position(), ui::PanelPosition::top);
    EXPECT_EQ(window_->geometry(), QRect(4, 30, 790, 500));
    EXPECT_EQ(window_->workbench()->sidebar()->width(), 230);
    EXPECT_NE(window_->sidebar()->container_widget("workbench.view.explorer"), nullptr);
}

TEST_F(WindowStateTest, TheStateIsAppliedBeforeTheWindowIsShown) {
    std::filesystem::create_directories(state_directory_);
    ASSERT_TRUE(platform::write_file(state_directory_ / "no-folder.json",
                                     R"({"layout.sidebar.visible": true})")
                    .has_value());
    ASSERT_TRUE(platform::write_file(state_directory_ / "global.json",
                                     R"({"window.x": 4, "window.y": 30, "window.width": 790,)"
                                     R"( "window.height": 500, "layout.sidebar.width": 240})")
                    .has_value());
    ui::MainWindowOptions options;
    options.state_directory = state_directory_;
    options.logger = logger_;
    window_ = std::make_unique<MainWindow>(std::move(options));
    EXPECT_FALSE(window_->isVisible());
    EXPECT_TRUE(sidebar_shown());
    EXPECT_EQ(window_->workbench()->size(ui::Part::sidebar), 240);
    EXPECT_EQ(window_->geometry(), QRect(4, 30, 790, 500));
}

TEST_F(WindowStateTest, TheEditorHasTheFocusWhenAShownSideBarIsRestored) {
    workspace_ = folder("first");
    create_window();
    window_->sidebar()->activate("workbench.view.explorer");
    close_window();

    create_window();
    window_->activateWindow();
    QApplication::processEvents();
    ASSERT_TRUE(sidebar_shown());
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(WindowStateTest, AFolderOpenedForTheFirstTimeShowsTheExplorerAndTheEditorHasTheFocus) {
    write("first/main.cpp", "int main() {}\n");
    workspace_ = folder("first");
    create_window();
    window_->activateWindow();
    QApplication::processEvents();
    EXPECT_TRUE(sidebar_shown());
    EXPECT_FALSE(panel_shown());
    EXPECT_NE(window_->sidebar()->container_widget("workbench.view.explorer"), nullptr);
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->resize(900, 360);
        QTest::qWait(300);
        window_->grab().save(QString::fromUtf8(directory) + "/side_bar_by_default.png");
    }
}

TEST_F(WindowStateTest, EachFolderAndAWindowWithoutOneHaveTheirOwnLayout) {
    workspace_ = folder("first");
    create_window();
    window_->workbench()->set_visible(ui::Part::sidebar, false);
    close_window();

    workspace_ = folder("second");
    create_window();
    EXPECT_TRUE(sidebar_shown());
    window_->workbench()->set_visible(ui::Part::panel, true);
    close_window();

    workspace_.reset();
    create_window();
    EXPECT_FALSE(sidebar_shown());
    EXPECT_FALSE(panel_shown());
    close_window();

    workspace_ = folder("first");
    create_window();
    EXPECT_FALSE(sidebar_shown());
    EXPECT_FALSE(panel_shown());
}

TEST_F(WindowStateTest, OpeningAndClosingAFolderGivesTheWindowItsLayoutAndSavesTheOneLeft) {
    write_workspace_state("second",
                          R"({"layout.sidebar.visible": false, "layout.panel.visible": true})");
    workspace_ = folder("first");
    create_window();
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    EXPECT_FALSE(sidebar_shown());
    EXPECT_TRUE(panel_shown());
    EXPECT_EQ(workspace_state("first").at("layout.sidebar.visible"), true);
    EXPECT_EQ(workspace_state("first").at("layout.panel.visible"), false);

    ASSERT_TRUE(window_->open_folder(scratch_ / "first"));
    EXPECT_TRUE(sidebar_shown());
    EXPECT_FALSE(panel_shown());

    window_->workbench()->set_visible(ui::Part::panel, true);
    window_->close_folder();
    EXPECT_FALSE(sidebar_shown());
    EXPECT_FALSE(panel_shown());
    EXPECT_EQ(workspace_state("first").at("layout.panel.visible"), true);

    close_window();
    EXPECT_EQ(state_of("no-folder.json").at("layout.sidebar.visible"), false);
    EXPECT_EQ(workspace_state("second").at("layout.panel.visible"), true);
}

TEST_F(WindowStateTest, AFolderOpenedFromAnEmptyWindowShowsItsExplorerAsItWasLeft) {
    std::filesystem::create_directories(scratch_ / "first" / "src");
    write("first/src/main.cpp", "int main() {}\n");
    write_workspace_state("first", R"({"explorer.expandedFolders": ["src"]})");
    create_window();
    ASSERT_FALSE(sidebar_shown());
    ASSERT_TRUE(window_->open_folder(scratch_ / "first"));
    EXPECT_TRUE(sidebar_shown());
    auto* explorer = qobject_cast<ui::ExplorerView*>(
        window_->sidebar()->container_widget("workbench.view.explorer"));
    ASSERT_NE(explorer, nullptr);
    EXPECT_TRUE(wait_until([&] {
        return explorer->expanded_folders() == std::vector<std::string>{"src"} &&
               explorer->model()->index_of(folder("first").folder / "src" / "main.cpp").isValid();
    }));

    // The view that exists shows the folder that is opened next.
    write("second/other.txt", "x");
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    EXPECT_EQ(explorer->folder_name(), "second");
    EXPECT_TRUE(wait_until([&] {
        return explorer->model()->index_of(folder("second").folder / "other.txt").isValid();
    }));
}

TEST_F(WindowStateTest, ChangingTheFolderLeavesZenMode) {
    write_workspace_state("second", R"({"layout.sidebar.visible": false})");
    workspace_ = folder("first");
    create_window();
    ASSERT_TRUE(window_->commands().execute("workbench.action.toggleZenMode"));
    ASSERT_TRUE(window_->zen_mode_active());
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    EXPECT_FALSE(window_->zen_mode_active());
    EXPECT_FALSE(sidebar_shown());
    EXPECT_TRUE(window_->workbench()->is_visible(ui::Part::activity_bar));
    EXPECT_EQ(workspace_state("first").at("layout.sidebar.visible"), true);
}

TEST_F(WindowStateTest, TheFocusStaysWhereItStillShowsAndElseGoesToTheEditor) {
    write_workspace_state("third", R"({"layout.sidebar.visible": false})");
    std::filesystem::create_directories(scratch_ / "third");
    workspace_ = folder("first");
    create_window();
    window_->activateWindow();
    QApplication::processEvents();
    auto* explorer = qobject_cast<ui::ExplorerView*>(
        window_->sidebar()->container_widget("workbench.view.explorer"));
    ASSERT_NE(explorer, nullptr);

    explorer->tree()->setFocus();
    ASSERT_EQ(QApplication::focusWidget(), explorer->tree());
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    QApplication::processEvents();
    EXPECT_EQ(QApplication::focusWidget(), explorer->tree());

    ASSERT_TRUE(window_->open_folder(scratch_ / "third"));
    QApplication::processEvents();
    EXPECT_EQ(QApplication::focusWidget(), window_->editor_area()->focused_group());

    ASSERT_TRUE(window_->open_folder(scratch_ / "first"));
    QApplication::processEvents();
    EXPECT_EQ(QApplication::focusWidget(), window_->editor_area()->focused_group());
}

TEST_F(WindowStateTest, AWindowClosedInZenModeSavesThePartsItHadOutsideIt) {
    create_window();
    window_->sidebar()->activate("workbench.view.explorer");
    ASSERT_TRUE(window_->commands().execute("workbench.action.toggleZenMode"));
    ASSERT_TRUE(window_->zen_mode_active());
    EXPECT_FALSE(sidebar_shown());
    close_window();
    EXPECT_EQ(state_of("no-folder.json").at("layout.sidebar.visible"), true);
    EXPECT_EQ(state_of("no-folder.json").at("layout.panel.visible"), false);

    create_window();
    EXPECT_TRUE(sidebar_shown());
    EXPECT_FALSE(window_->zen_mode_active());
}

TEST_F(WindowStateTest, ADamagedStateFileDoesNotStopTheStart) {
    std::filesystem::create_directories(state_directory_);
    ASSERT_TRUE(platform::write_file(state_directory_ / "global.json", "{not json").has_value());
    ASSERT_TRUE(platform::write_file(state_directory_ / "no-folder.json", "[]").has_value());
    create_window();
    EXPECT_FALSE(sidebar_shown());
    EXPECT_TRUE(logger_->contains(core::LogLevel::warning, "global.json", "state"));
    EXPECT_TRUE(logger_->contains(core::LogLevel::warning, "no-folder.json", "state"));
}

TEST_F(WindowStateTest, AWindowThatIsNotClosedWritesNothingWhenItIsDestroyed) {
    create_window();
    window_->sidebar()->activate("workbench.view.explorer");
    window_.reset();
    EXPECT_FALSE(std::filesystem::exists(state_directory_));
}

TEST_F(WindowStateTest, ASavedSizeThatIsTheDefaultIsNotScaledByTheZoomOfTheSettings) {
    std::filesystem::create_directories(state_directory_);
    ASSERT_TRUE(
        platform::write_file(state_directory_ / "global.json", R"({"layout.sidebar.width": 300})")
            .has_value());
    ASSERT_TRUE(platform::write_file(state_directory_ / "no-folder.json",
                                     R"({"layout.sidebar.visible": true})")
                    .has_value());
    settings_file_ = write("settings.json", R"({"window.zoomLevel": 1})");
    create_window();
    EXPECT_EQ(window_->workbench()->size(ui::Part::sidebar), 300);
}

namespace {

class ExpandedFoldersTest : public WindowStateTest {
protected:
    void SetUp() override {
        WindowStateTest::SetUp();
        for (const char* name : {"first", "second"}) {
            std::filesystem::create_directories(scratch_ / name / "src" / "util");
            std::filesystem::create_directories(scratch_ / name / "docs");
            // Beside it, so that `src` and `util` keep a row each.
            EXPECT_TRUE(platform::write_file(scratch_ / name / "src" / "a.txt", "a"));
        }
    }

    ui::ExplorerView* explorer() const {
        return qobject_cast<ui::ExplorerView*>(
            window_->sidebar()->container_widget("workbench.view.explorer"));
    }
    // Shows the explorer of the window's folder and waits until its folder has been read.
    ui::ExplorerView* show_explorer() {
        window_->sidebar()->activate("workbench.view.explorer");
        ui::ExplorerView* view = explorer();
        EXPECT_TRUE(wait_until([&] { return !view->model()->loading(); }));
        return view;
    }
    void expand(const std::string& folder, const std::string& path) {
        ui::ExplorerView* view = explorer();
        const QModelIndex index = view->model()->index_of(window_->workspace()->folder / path);
        ASSERT_TRUE(index.isValid()) << folder << "/" << path;
        view->tree()->expand(index);
        ASSERT_TRUE(wait_until([&] { return !view->model()->loading(); }));
    }
    bool wait_expanded(const std::vector<std::string>& folders) {
        return wait_until([&] {
            return explorer() && !explorer()->model()->loading() &&
                   explorer()->expanded_folders() == folders;
        });
    }
    nlohmann::json saved_folders(const std::string& name) const {
        return workspace_state(name).value("explorer.expandedFolders", nlohmann::json());
    }
};

} // namespace

TEST_F(ExpandedFoldersTest, AFolderOpensWithTheFoldersThatWereExpandedInIt) {
    workspace_ = folder("first");
    create_window();
    show_explorer();
    expand("first", "src");
    expand("first", "src/util");
    close_window();
    EXPECT_EQ(saved_folders("first"), nlohmann::json({"src", "src/util"}));

    workspace_ = folder("second");
    create_window();
    show_explorer();
    EXPECT_TRUE(explorer()->expanded_folders().empty());
    expand("second", "docs");
    close_window();
    EXPECT_EQ(saved_folders("first"), nlohmann::json({"src", "src/util"}));
    EXPECT_EQ(saved_folders("second"), nlohmann::json({"docs"}));

    workspace_ = folder("first");
    create_window();
    ASSERT_TRUE(wait_expanded({"src", "src/util"}));
    const QModelIndex util =
        explorer()->model()->index_of(window_->workspace()->folder / "src" / "util");
    ASSERT_TRUE(util.isValid());
    EXPECT_TRUE(explorer()->tree()->isExpanded(util));
}

TEST_F(ExpandedFoldersTest, AFolderDeletedInTheMeantimeIsDropped) {
    workspace_ = folder("first");
    create_window();
    show_explorer();
    expand("first", "src");
    expand("first", "docs");
    close_window();
    std::filesystem::remove_all(scratch_ / "first" / "docs");

    create_window();
    ASSERT_TRUE(wait_expanded({"src"}));
    close_window();
    EXPECT_EQ(saved_folders("first"), nlohmann::json({"src"}));
}

TEST_F(ExpandedFoldersTest, OpeningAnotherFolderSavesTheOneLeftAndRestoresTheNewOne) {
    std::filesystem::create_directories(state_directory_ / "workspaces");
    ASSERT_TRUE(
        platform::write_file(state_directory_ / "workspaces" / (folder("second").id + ".json"),
                             R"({"explorer.expandedFolders": ["docs"]})")
            .has_value());
    workspace_ = folder("first");
    create_window();
    show_explorer();
    expand("first", "src");
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    EXPECT_EQ(saved_folders("first"), nlohmann::json({"src"}));
    EXPECT_TRUE(wait_expanded({"docs"}));
    ASSERT_TRUE(window_->open_folder(scratch_ / "first"));
    EXPECT_TRUE(wait_expanded({"src"}));
    close_window();
    EXPECT_EQ(saved_folders("first"), nlohmann::json({"src"}));
    EXPECT_EQ(saved_folders("second"), nlohmann::json({"docs"}));
}

TEST_F(ExpandedFoldersTest, AnExplorerThatIsNeverShownKeepsWhatWasSaved) {
    workspace_ = folder("first");
    create_window();
    show_explorer();
    expand("first", "src");
    window_->workbench()->set_visible(ui::Part::sidebar, false);
    close_window();

    create_window();
    ASSERT_EQ(explorer(), nullptr);
    window_->workbench()->set_visible(ui::Part::panel, true);
    close_window();
    EXPECT_EQ(saved_folders("first"), nlohmann::json({"src"}));

    create_window();
    window_->workbench()->set_visible(ui::Part::sidebar, true);
    EXPECT_TRUE(wait_expanded({"src"}));
}

TEST_F(ExpandedFoldersTest, AnExpandedFolderIsWrittenShortlyAfterwards) {
    workspace_ = folder("first");
    create_window();
    show_explorer();
    // The layout has been written, so that only the folder can lead to the next write.
    ASSERT_TRUE(wait_until([&] { return saved_folders("first") == nlohmann::json::array(); }));
    expand("first", "src");
    EXPECT_TRUE(wait_until([&] { return saved_folders("first") == nlohmann::json({"src"}); }));
    explorer()->tree()->collapse(
        explorer()->model()->index_of(window_->workspace()->folder / "src"));
    EXPECT_TRUE(wait_until([&] { return saved_folders("first") == nlohmann::json::array(); }));
}

TEST_F(ExpandedFoldersTest, ASavedValueThatIsNoListGivesACollapsedTree) {
    std::filesystem::create_directories(state_directory_ / "workspaces");
    ASSERT_TRUE(platform::write_file(
                    state_directory_ / "workspaces" / (folder("first").id + ".json"),
                    R"({"explorer.expandedFolders": "src", "layout.sidebar.visible": true})")
                    .has_value());
    workspace_ = folder("first");
    create_window();
    ASSERT_NE(explorer(), nullptr);
    EXPECT_TRUE(wait_expanded({}));
}

TEST_F(ExplorerDragWindowTest, TheSettingSaysWhetherADragAsksAndAppliesWhileTheWindowRuns) {
    settings_file_ = write("settings.json", R"({"explorer.confirmDragAndDrop": false})");
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    drag(explorer, project() / "a.txt", project() / "src");
    EXPECT_TRUE(std::filesystem::exists(project() / "src" / "a.txt"));
    EXPECT_TRUE(move_questions_.empty());

    window_->change_setting("explorer.confirmDragAndDrop", true);
    ASSERT_TRUE(platform::write_file(project() / "b.txt", "beta").has_value());
    ASSERT_TRUE(
        wait_until([&] { return explorer->model()->index_of(project() / "b.txt").isValid(); }));
    drag(explorer, project() / "b.txt", project() / "src");
    EXPECT_EQ(move_questions_.size(), 1U);
}

TEST_F(ExplorerDragWindowTest, DoNotAskAgainIsWrittenToTheSettingsAndTheNextMoveDoesNotAsk) {
    settings_file_ = write("settings.json", "{}");
    auto* explorer = start();
    if (!explorer) {
        return;
    }
    ASSERT_TRUE(platform::write_file(project() / "b.txt", "beta").has_value());
    ASSERT_TRUE(
        wait_until([&] { return explorer->model()->index_of(project() / "b.txt").isValid(); }));

    move_answer_ = {.move = false, .do_not_ask_again = true};
    drag(explorer, project() / "a.txt", project() / "src");
    EXPECT_TRUE(std::filesystem::exists(project() / "a.txt"));
    EXPECT_EQ(*platform::read_file(settings_file_), "{}");

    move_answer_ = {.move = true, .do_not_ask_again = true};
    drag(explorer, project() / "a.txt", project() / "src");
    EXPECT_TRUE(std::filesystem::exists(project() / "src" / "a.txt"));
    EXPECT_NE(platform::read_file(settings_file_)->find("\"explorer.confirmDragAndDrop\": false"),
              std::string::npos);

    drag(explorer, project() / "b.txt", project() / "src");
    EXPECT_TRUE(std::filesystem::exists(project() / "src" / "b.txt"));
    EXPECT_EQ(move_questions_.size(), 2U);
}

namespace {

// Gives the files it was made with in one batch.
class ListedFiles final : public ui::FileSource {
public:
    ListedFiles(std::vector<std::string> files, std::optional<Error> error)
        : files_(std::move(files)), error_(std::move(error)) {}
    search::ListingBatch read(std::chrono::milliseconds) override {
        return {.files = std::exchange(files_, {}), .finished = true, .error = error_};
    }

private:
    std::vector<std::string> files_;
    std::optional<Error> error_;
};

class QuickOpenWindowTest : public MainWindowKeysTest {
protected:
    void SetUp() override {
        MainWindowKeysTest::SetUp();
        for (const char* name : {"a.txt", "b.txt", "src/main.cpp", "src/util.cpp"}) {
            std::filesystem::create_directories((scratch_ / "project" / name).parent_path());
            EXPECT_TRUE(platform::write_file(project() / name, name).has_value());
        }
        workspace_ = *core::Workspace::open(scratch_ / "project");
        list_files_ = [this](const std::filesystem::path& folder,
                             const core::FileSearchOptions& options) -> ui::FileSourceFactory {
            listed_folder_ = folder;
            listed_options_ = options;
            return [files = files_,
                    error =
                        listing_error_]() -> std::expected<std::unique_ptr<ui::FileSource>, Error> {
                return std::make_unique<ListedFiles>(files, error);
            };
        };
    }
    std::filesystem::path project() const {
        return std::filesystem::canonical(scratch_) / "project";
    }
    bool open(const std::string& name) {
        return window_->open_file(QString::fromStdString((project() / name).string()));
    }

    ui::QuickOpen& quick_open() {
        return *window_->quick_open();
    }
    ui::QuickPick* pick() {
        return window_->quick_open()->pick();
    }
    void go_to_file() {
        ASSERT_TRUE(window_->commands().execute("workbench.action.quickOpen"));
    }
    // The labels and descriptions that show, as "label|description".
    std::vector<std::string> rows() {
        std::vector<std::string> rows;
        for (const std::size_t item : pick()->shown_items()) {
            rows.push_back((pick()->items()[item].label + "|" + pick()->items()[item].description)
                               .toStdString());
        }
        return rows;
    }
    void filter(const char* text) {
        pick()->filter_field()->setText(text);
        ASSERT_TRUE(wait_until([&] { return quick_open().is_complete(); }));
    }
    void enter() {
        QTest::keyClick(pick()->filter_field(), Qt::Key_Return);
    }
    // Empty for a document without a file, and for a group without a tab.
    std::filesystem::path shown_path() {
        const workbench::EditorGroup* group =
            window_->editor_layout().group(window_->editor_layout().focused());
        if (!group || !group->active) {
            return {};
        }
        return group->tabs[*group->active].file_path().value_or(std::filesystem::path());
    }

    std::vector<std::string> files_ = {"a.txt", "b.txt", "src/main.cpp", "src/util.cpp"};
    std::optional<Error> listing_error_;
    std::filesystem::path listed_folder_;
    core::FileSearchOptions listed_options_;
};

} // namespace

namespace {

// The name of the preview tab of the focused group.
std::optional<std::string> preview_name(const workbench::EditorLayout& layout) {
    const workbench::EditorGroup* group = layout.group(layout.focused());
    if (!group || !group->preview) {
        return std::nullopt;
    }
    return group->preview->file_path()->filename().string();
}

} // namespace

TEST_F(QuickOpenWindowTest, TheChosenFileOpensAsAKeptTabByDefault) {
    create_active_window();
    ASSERT_TRUE(open("a.txt"));
    go_to_file();
    filter("b.txt");
    enter();
    EXPECT_EQ(shown_path(), project() / "b.txt");
    EXPECT_EQ(preview_name(window_->editor_layout()), std::nullopt);
}

TEST_F(QuickOpenWindowTest, TheChosenFileOpensAsAPreviewWithTheSettingForQuickOpen) {
    settings_file_ =
        write("settings.json", R"j({"workbench.editor.enablePreviewFromQuickOpen": true})j");
    create_active_window();
    ASSERT_TRUE(open("a.txt"));
    go_to_file();
    filter("b.txt");
    enter();
    EXPECT_EQ(shown_path(), project() / "b.txt");
    EXPECT_EQ(preview_name(window_->editor_layout()), "b.txt");
    const workbench::EditorGroup* group =
        window_->editor_layout().group(window_->editor_layout().focused());
    const std::size_t tabs = group->tabs.size();
    const std::size_t documents = window_->open_document_count();

    go_to_file();
    filter("util");
    enter();
    EXPECT_EQ(group->tabs.size(), tabs);
    EXPECT_EQ(window_->open_document_count(), documents);
    EXPECT_EQ(shown_path(), project() / "src" / "util.cpp");
    EXPECT_EQ(preview_name(window_->editor_layout()), "util.cpp");
}

TEST_F(QuickOpenWindowTest, AFileThatIsOpenAlreadyKeepsItsStateWhenGoToFileChoosesItAsAPreview) {
    settings_file_ =
        write("settings.json", R"j({"workbench.editor.enablePreviewFromQuickOpen": true})j");
    create_active_window();
    ASSERT_TRUE(open("a.txt"));
    go_to_file();
    filter("a.txt");
    enter();
    EXPECT_EQ(shown_path(), project() / "a.txt");
    EXPECT_EQ(preview_name(window_->editor_layout()), std::nullopt);
}

TEST_F(QuickOpenWindowTest, NoPreviewsOpenWhenTheyAreTurnedOffWhateverQuickOpenSays) {
    settings_file_ = write("settings.json", R"j({"workbench.editor.enablePreview": false,
                                                 "workbench.editor.enablePreviewFromQuickOpen": true})j");
    create_active_window();
    go_to_file();
    filter("b.txt");
    enter();
    EXPECT_EQ(preview_name(window_->editor_layout()), std::nullopt);
}

TEST_F(QuickOpenWindowTest, TheChosenFileOpensInTheFocusedGroup) {
    create_active_window();
    ASSERT_TRUE(open("a.txt"));
    ASSERT_TRUE(window_->commands().execute("workbench.action.splitEditorRight"));
    const workbench::GroupId second = window_->editor_layout().focused();
    go_to_file();
    EXPECT_EQ(listed_folder_, window_->workspace()->folder);
    filter("main");
    ASSERT_EQ(rows(), std::vector<std::string>{"main.cpp|src"});
    enter();
    EXPECT_FALSE(pick()->isVisible());
    EXPECT_EQ(window_->editor_layout().focused(), second);
    ASSERT_EQ(shown_path(), window_->workspace()->folder / "src" / "main.cpp");
    EXPECT_EQ(current_text(), "src/main.cpp");
}

TEST_F(QuickOpenWindowTest, TheFilesThatWereShownAreOfferedNewestFirstWithClosedOnes) {
    create_active_window();
    ASSERT_TRUE(open("a.txt"));
    ASSERT_TRUE(open("src/main.cpp"));
    ASSERT_TRUE(open("b.txt"));
    ASSERT_TRUE(open("a.txt"));
    go_to_file();
    EXPECT_EQ(rows(), (std::vector<std::string>{"a.txt|", "b.txt|", "main.cpp|src"}));
    QTest::keyClick(pick()->filter_field(), Qt::Key_Escape);

    // A closed file stays in the list, and one that is gone leaves it.
    // The untitled document that the window started with and the three files.
    for (int i = 0; i < 4; ++i) {
        ASSERT_TRUE(window_->close_document(0));
    }
    ASSERT_EQ(window_->open_document_count(), 0U);
    std::filesystem::remove(project() / "b.txt");
    go_to_file();
    // Closing shows the tab that takes the place of the closed one, which counts as shown.
    std::vector<std::string> listed = rows();
    std::ranges::sort(listed);
    ASSERT_EQ(listed, (std::vector<std::string>{"a.txt|", "main.cpp|src"}));
    const std::string second = rows()[1];
    QTest::keyClick(pick()->filter_field(), Qt::Key_Down);
    enter();
    EXPECT_EQ(shown_path().filename().string(), second.substr(0, second.find('|')));
}

TEST_F(QuickOpenWindowTest, AFileOutsideTheFolderIsShownWithItsDirectory) {
    create_active_window();
    const auto outside = write("outside.txt", "O");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(outside.string())));
    go_to_file();
    EXPECT_EQ(rows(), std::vector<std::string>{"outside.txt|" + outside.parent_path().string()});
}

TEST_F(QuickOpenWindowTest, WithoutAFolderTheOpenDocumentsAreListed) {
    workspace_.reset();
    create_active_window();
    ASSERT_TRUE(open("a.txt"));
    ASSERT_TRUE(open("b.txt"));
    ASSERT_TRUE(window_->commands().execute("workbench.action.files.newUntitledFile"));
    ASSERT_TRUE(open("a.txt"));
    go_to_file();
    const std::vector<std::string> shown = rows();
    ASSERT_GE(shown.size(), 3U);
    EXPECT_EQ(shown[0].substr(0, 6), "a.txt|");
    EXPECT_EQ(shown[1].substr(0, 9), "Untitled-");
    EXPECT_EQ(shown[2].substr(0, 6), "b.txt|");
    filter("untit");
    enter();
    EXPECT_FALSE(window_->current_uri().file_path().has_value());
    EXPECT_TRUE(listed_folder_.empty());
}

TEST_F(QuickOpenWindowTest, WithoutRipgrepTheOpenDocumentsAreListedAndTheStatusBarSaysWhy) {
    list_files_ = {};
    create_active_window();
    ASSERT_TRUE(open("a.txt"));
    go_to_file();
    EXPECT_TRUE(pick()->isVisible());
    EXPECT_TRUE(window_->status_bar().message().contains("ripgrep"))
        << window_->status_bar().message().toStdString();
    filter("a.t");
    EXPECT_EQ(rows(), std::vector<std::string>{"a.txt|"});
}

TEST_F(QuickOpenWindowTest, AFailedListingIsReportedInTheStatusBar) {
    listing_error_ = Error{ErrorCode::io_error, "src cannot be read"};
    create_active_window();
    go_to_file();
    ASSERT_TRUE(wait_until([&] {
        return window_->status_bar().message() == "Listing the files failed: src cannot be read";
    }));
}

TEST_F(QuickOpenWindowTest, TheSearchSettingsReachTheListing) {
    settings_file_ =
        write("settings.json",
              R"({"search.exclude": {"**/dist": true}, "search.followSymlinks": false})");
    create_active_window();
    go_to_file();
    EXPECT_NE(std::ranges::find(listed_options_.excludes, "**/dist"),
              listed_options_.excludes.end());
    EXPECT_FALSE(listed_options_.follow_symlinks);
}

TEST_F(QuickOpenWindowTest, AWrongSearchSettingIsLogged) {
    settings_file_ = write("settings.json", R"({"search.useIgnoreFiles": "no"})");
    create_window();
    EXPECT_TRUE(logger_->contains(core::LogLevel::warning, "search.useIgnoreFiles", "settings"));
}

TEST_F(QuickOpenWindowTest, TheKeysOpenItAndPressedAgainMoveDown) {
    create_active_window();
    ASSERT_TRUE(open("a.txt"));
    ASSERT_TRUE(open("b.txt"));
    window_->view()->setFocus();
    for (const Qt::Key key : {Qt::Key_P, Qt::Key_E}) {
        QTest::keyClick(QApplication::focusWidget(), key, Qt::ControlModifier);
        ASSERT_TRUE(pick()->isVisible()) << static_cast<char>(key);
        EXPECT_EQ(pick()->active_item(), 0U);
        QTest::keyClick(QApplication::focusWidget(), key, Qt::ControlModifier);
        EXPECT_EQ(pick()->active_item(), 1U);
        QTest::keyClick(pick()->filter_field(), Qt::Key_Escape);
        ASSERT_FALSE(pick()->isVisible());
    }
}

TEST_F(QuickOpenWindowTest, ARenamedFileIsOfferedUnderItsNewNameInItsPlace) {
    create_active_window();
    ASSERT_TRUE(open("a.txt"));
    // Not the shown document, which would be recorded again when its name changes.
    ASSERT_TRUE(open("b.txt"));
    window_->sidebar()->activate("workbench.view.explorer");
    auto* explorer = qobject_cast<ui::ExplorerView*>(
        window_->sidebar()->container_widget("workbench.view.explorer"));
    ASSERT_NE(explorer, nullptr);
    std::filesystem::rename(project() / "a.txt", project() / "renamed.txt");
    emit explorer->renamed(
        QString::fromStdString((window_->workspace()->folder / "a.txt").string()),
        QString::fromStdString((window_->workspace()->folder / "renamed.txt").string()));
    go_to_file();
    EXPECT_EQ(rows(), (std::vector<std::string>{"b.txt|", "renamed.txt|"}));
}

TEST_F(QuickOpenWindowTest, ItListsTheFilesOfTheFolderWithRipgrep) {
    list_files_ = {};
    const char* override_path = std::getenv("ANVIL_RG");
    const char* path_variable = std::getenv("PATH");
    ripgrep_ = search::find_ripgrep({.override_path = override_path ? override_path : "",
                                     .vscode_dir = ANVIL_VSCODE_DIR,
                                     .path_variable = path_variable ? path_variable : ""});
    if (!ripgrep_) {
        ASSERT_EQ(std::getenv("ANVIL_REQUIRE_RIPGREP"), nullptr) << "ripgrep is required";
        GTEST_SKIP() << "needs ripgrep";
    }
    std::filesystem::create_directories(project() / "node_modules");
    ASSERT_TRUE(platform::write_file(project() / "node_modules" / "util.js", "x").has_value());
    create_active_window();
    go_to_file();
    filter("util");
    ASSERT_EQ(rows(), std::vector<std::string>{"util.cpp|src"});
    enter();
    EXPECT_EQ(shown_path(), window_->workspace()->folder / "src" / "util.cpp");

    // A file made since is there the next time.
    ASSERT_TRUE(platform::write_file(project() / "later.txt", "x").has_value());
    go_to_file();
    filter("later");
    EXPECT_EQ(rows(), std::vector<std::string>{"later.txt|"});
}

namespace {

// The popup that Go to File and the command palette share.
class QuickAccessTest : public QuickOpenWindowTest {
protected:
    void SetUp() override {
        QuickOpenWindowTest::SetUp();
        create_active_window();
        ASSERT_TRUE(open("a.txt"));
        window_->view()->setFocus();
    }
    QLineEdit* field() {
        return pick()->filter_field();
    }
    void keys(Qt::Key key, Qt::KeyboardModifiers modifiers = {}) {
        QTest::keyClick(QApplication::focusWidget(), key, modifiers);
    }
    bool shows_commands() {
        return std::ranges::any_of(
            rows(), [](const std::string& row) { return row.starts_with("Go to Line/Column..."); });
    }
};

} // namespace

TEST_F(QuickAccessTest, TypingTheArrowTurnsTheFilesIntoTheCommandsAndRemovingItTurnsBack) {
    keys(Qt::Key_P, Qt::ControlModifier);
    EXPECT_EQ(pick(), window_->command_palette());
    EXPECT_EQ(field()->text(), "");
    ASSERT_TRUE(quick_open().is_open());
    QTest::keyClicks(field(), ">go to line");
    EXPECT_FALSE(quick_open().is_open());
    ASSERT_TRUE(shows_commands()) << ::testing::PrintToString(rows());
    EXPECT_EQ(field()->placeholderText(), "Type the name of a command to run");

    field()->setText("util");
    ASSERT_TRUE(quick_open().is_open());
    ASSERT_TRUE(wait_until([&] { return rows() == std::vector<std::string>{"util.cpp|src"}; }));
    EXPECT_EQ(field()->placeholderText(), "Search files by name");

    // Choosing opens the file, and the focus goes back to the editor.
    enter();
    EXPECT_EQ(shown_path(), window_->workspace()->folder / "src" / "util.cpp");
    EXPECT_FALSE(pick()->isVisible());
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(QuickAccessTest, TheCommandPaletteWithItsArrowRemovedSearchesFilesAndRunsNoCommand) {
    keys(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(field()->text(), ">");
    ASSERT_TRUE(shows_commands());
    keys(Qt::Key_Backspace);
    EXPECT_EQ(field()->text(), "");
    ASSERT_TRUE(quick_open().is_open());
    EXPECT_EQ(rows(), std::vector<std::string>{"a.txt|"});
    // Back to the commands, one of which runs as a command and opens no file.
    QTest::keyClicks(field(), ">go to line");
    enter();
    EXPECT_TRUE(pick()->isVisible());
    EXPECT_EQ(field()->text(), ":");
    EXPECT_EQ(shown_path(), window_->workspace()->folder / "a.txt");
}

TEST_F(QuickAccessTest, ChoosingAFileRunsNoCommandThatThePaletteListedBefore) {
    // A command with an effect that lasts, run from the palette so that it is listed first.
    keys(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
    field()->setText(">toggle primary side bar visibility");
    ASSERT_FALSE(rows().empty());
    enter();
    const bool sidebar = window_->workbench()->is_visible(ui::Part::sidebar);

    keys(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
    const int tabs = window_->tab_strip()->count();
    field()->setText("main");
    ASSERT_TRUE(wait_until([&] { return rows() == std::vector<std::string>{"main.cpp|src"}; }));
    enter();
    EXPECT_EQ(shown_path(), window_->workspace()->folder / "src" / "main.cpp");
    EXPECT_EQ(window_->tab_strip()->count(), tabs + 1);
    EXPECT_EQ(window_->workbench()->is_visible(ui::Part::sidebar), sidebar);
    EXPECT_FALSE(window_->command_palette()->isVisible());
    EXPECT_FALSE(pick()->isVisible());
}

TEST_F(QuickAccessTest, TheKeysSwitchTheOpenPopup) {
    keys(Qt::Key_P, Qt::ControlModifier);
    keys(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_FALSE(quick_open().is_open());
    EXPECT_EQ(field()->text(), ">");
    EXPECT_TRUE(shows_commands());
    keys(Qt::Key_P, Qt::ControlModifier);
    EXPECT_TRUE(quick_open().is_open());
    EXPECT_EQ(field()->text(), "");
    EXPECT_EQ(rows(), std::vector<std::string>{"a.txt|"});
    keys(Qt::Key_Escape);
    EXPECT_FALSE(pick()->isVisible());
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(QuickAccessTest, TheCursorStaysWhereTheArrowIsTypedOrRemoved) {
    keys(Qt::Key_P, Qt::ControlModifier);
    QTest::keyClicks(field(), "line");
    field()->setCursorPosition(0);
    QTest::keyClicks(field(), ">");
    EXPECT_FALSE(quick_open().is_open());
    EXPECT_EQ(field()->cursorPosition(), 1);
    keys(Qt::Key_Backspace);
    EXPECT_TRUE(quick_open().is_open());
    EXPECT_EQ(field()->text(), "line");
    EXPECT_EQ(field()->cursorPosition(), 0);
}

TEST_F(QuickAccessTest, AnotherListStaysWhatItIsWhateverIsTypedAndFiltersAsItDid) {
    keys(Qt::Key_P, Qt::ControlModifier);
    keys(Qt::Key_Escape);
    ASSERT_TRUE(window_->commands().execute("workbench.action.editor.changeLanguageMode"));
    ASSERT_TRUE(pick()->isVisible());
    const std::size_t languages = pick()->shown_items().size();
    QTest::keyClicks(field(), "python");
    EXPECT_LT(pick()->shown_items().size(), languages);
    field()->setText(">");
    EXPECT_FALSE(quick_open().is_open());
    EXPECT_NE(field()->placeholderText(), "Type the name of a command to run");
    field()->setText("");
    EXPECT_FALSE(quick_open().is_open());
    EXPECT_EQ(pick()->shown_items().size(), languages);
}

TEST_F(QuickAccessTest, AListThatIsReplacedIsDismissedSoThatAPreviewIsUndone) {
    const QColor before = window_->colors().color("editor.background");
    ASSERT_TRUE(window_->commands().execute("workbench.action.selectTheme"));
    ASSERT_TRUE(pick()->isVisible());
    // The preview of another theme: some row changes the background.
    for (std::size_t i = 0;
         i < pick()->shown_items().size() && window_->colors().color("editor.background") == before;
         ++i) {
        keys(Qt::Key_Down);
    }
    ASSERT_NE(window_->colors().color("editor.background"), before);
    keys(Qt::Key_P, Qt::ControlModifier);
    EXPECT_TRUE(quick_open().is_open());
    EXPECT_EQ(window_->colors().color("editor.background"), before);
}

namespace {

// Go to Line in the popup of quick access, over a document of numbered lines.
class QuickAccessLineTest : public QuickAccessTest {
protected:
    void SetUp() override {
        QuickAccessTest::SetUp();
        std::string text;
        for (int i = 0; i < 200; ++i) {
            text += "line " + std::to_string(i) + "\n";
        }
        ASSERT_TRUE(platform::write_file(project() / "lines.txt", text).has_value());
        ASSERT_TRUE(open("lines.txt"));
        window_->view()->setFocus();
        QApplication::processEvents();
    }
    // The line of the caret, counting from 1.
    std::size_t line() {
        const core::Document& document = *window_->current_document();
        return document.text().position_at(document.selections().primary().active).line + 1;
    }
    int scroll() {
        return window_->view()->verticalScrollBar()->value();
    }
    std::string item() {
        return pick()->items().empty() ? std::string() : pick()->items()[0].label.toStdString();
    }
    bool goes_to_line() {
        return field()->placeholderText() == "Type a line number, then : and a column";
    }
    std::size_t places() {
        return window_->navigation_history().selections().entries().size();
    }
};

} // namespace

TEST_F(QuickAccessLineTest, TheColonTurnsTheFilesIntoGoToLineAndRemovingItTurnsBack) {
    keys(Qt::Key_P, Qt::ControlModifier);
    QTest::keyClicks(field(), ":150");
    EXPECT_FALSE(quick_open().is_open());
    ASSERT_TRUE(goes_to_line());
    EXPECT_EQ(line(), 150U);
    EXPECT_EQ(item(), "Press 'Enter' to go to line 150 or enter colon : to add a column number.");

    field()->setCursorPosition(1);
    keys(Qt::Key_Backspace);
    EXPECT_EQ(field()->text(), "150");
    EXPECT_EQ(field()->cursorPosition(), 0);
    EXPECT_TRUE(quick_open().is_open());
    EXPECT_FALSE(goes_to_line());
    EXPECT_EQ(line(), 1U);
}

TEST_F(QuickAccessLineTest, TheColonInPlaceOfTheArrowTurnsTheCommandsIntoGoToLine) {
    keys(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier);
    field()->setText(":7");
    ASSERT_TRUE(goes_to_line());
    EXPECT_EQ(line(), 7U);
    field()->setText(">");
    EXPECT_TRUE(shows_commands());
    EXPECT_EQ(line(), 1U);
}

TEST_F(QuickAccessLineTest, GoToLineOpensThePopupWithTheColonAndAgainLeavesItAlone) {
    const std::size_t before = places();
    keys(Qt::Key_G, Qt::ControlModifier);
    ASSERT_TRUE(pick()->isVisible());
    EXPECT_EQ(field()->text(), ":");
    ASSERT_TRUE(goes_to_line());
    QTest::keyClicks(field(), "42");
    keys(Qt::Key_G, Qt::ControlModifier);
    EXPECT_EQ(field()->text(), ":42");
    EXPECT_EQ(line(), 42U);
    enter();
    EXPECT_FALSE(pick()->isVisible());
    EXPECT_EQ(line(), 42U);
    EXPECT_EQ(places(), before + 1);
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(QuickAccessLineTest, EnterKeepsThePlaceAlsoAfterASwitch) {
    const std::size_t before = places();
    keys(Qt::Key_P, Qt::ControlModifier);
    QTest::keyClicks(field(), ":90");
    enter();
    EXPECT_EQ(line(), 90U);
    EXPECT_EQ(places(), before + 1);
    // The popup is the files' again the next time, and a file chosen then moves no caret.
    keys(Qt::Key_P, Qt::ControlModifier);
    EXPECT_TRUE(quick_open().is_open());
    keys(Qt::Key_Escape);
    EXPECT_EQ(line(), 90U);
}

TEST_F(QuickAccessLineTest, TurningIntoAnotherUsePutsTheCaretAndTheScrollBack) {
    const std::vector<std::function<void()>> leave = {
        [&] { field()->setText(""); },
        [&] { field()->setText(">"); },
        [&] { keys(Qt::Key_P, Qt::ControlModifier); },
        [&] { keys(Qt::Key_P, Qt::ControlModifier | Qt::ShiftModifier); },
        [&] { window_->commands().execute("workbench.action.editor.changeLanguageMode"); },
        [&] { keys(Qt::Key_Escape); },
        [&] {
            // The focus leaving the popup.
            window_->view()->setFocus();
        },
    };
    for (std::size_t i = 0; i < leave.size(); ++i) {
        window_->view()->setFocus();
        const std::size_t places_before = places();
        keys(Qt::Key_G, Qt::ControlModifier);
        QTest::keyClicks(field(), "180");
        QApplication::processEvents();
        ASSERT_EQ(line(), 180U) << i;
        ASSERT_NE(scroll(), 0) << i;
        leave[i]();
        QApplication::processEvents();
        EXPECT_EQ(line(), 1U) << i;
        EXPECT_EQ(scroll(), 0) << i;
        EXPECT_EQ(places(), places_before) << i;
        keys(Qt::Key_Escape);
        ASSERT_FALSE(pick()->isVisible()) << i;
    }
}

TEST_F(QuickAccessLineTest, WithNoDocumentTheItemSaysSoAndEnterDoesNothing) {
    ASSERT_TRUE(window_->commands().execute("workbench.action.splitEditorRight"));
    keys(Qt::Key_G, Qt::ControlModifier);
    ASSERT_TRUE(pick()->isVisible());
    EXPECT_EQ(item(), "Open a text editor first to go to a line.");
    QTest::keyClicks(field(), "5");
    EXPECT_EQ(item(), "Open a text editor first to go to a line.");
    enter();
    EXPECT_TRUE(pick()->isVisible());
    field()->setText("");
    EXPECT_TRUE(quick_open().is_open());
    field()->setText(":");
    EXPECT_EQ(item(), "Open a text editor first to go to a line.");
}

TEST_F(QuickAccessLineTest, AnotherListStaysWhatItIsWhenAColonIsTyped) {
    ASSERT_TRUE(window_->commands().execute("workbench.action.editor.changeLanguageMode"));
    const QString placeholder = field()->placeholderText();
    field()->setText(":3");
    EXPECT_EQ(field()->placeholderText(), placeholder);
    EXPECT_FALSE(goes_to_line());
    EXPECT_EQ(line(), 1U);
}

namespace {

// An extension that starts for a file that matches a pattern, with the window's search settings.
class WorkspaceContainsWindowTest : public MainWindowTest {
protected:
    // False when the test has to skip.
    bool start(const std::string& settings) {
        const char* override_path = std::getenv("ANVIL_RG");
        const char* path_variable = std::getenv("PATH");
        ripgrep_ = search::find_ripgrep({.override_path = override_path ? override_path : "",
                                         .vscode_dir = ANVIL_VSCODE_DIR,
                                         .path_variable = path_variable ? path_variable : ""});
        if (!ripgrep_) {
            EXPECT_EQ(std::getenv("ANVIL_REQUIRE_RIPGREP"), nullptr) << "ripgrep is required";
            return false;
        }
        for (const char* name : {"first/dist", "second/sub"}) {
            std::filesystem::create_directories(scratch_ / name);
        }
        EXPECT_TRUE(platform::write_file(scratch_ / "first/dist/a.fixture", "x").has_value());
        EXPECT_TRUE(platform::write_file(scratch_ / "second/sub/b.fixture", "x").has_value());
        settings_file_ = write("settings.json", settings);
        extension_dirs_ = {ANVIL_ACTIVATION_GLOB_EXTENSION};
        workspace_ = *core::Workspace::open(scratch_ / "first");
        create_window(true);
        return !::testing::Test::IsSkipped() && window_ != nullptr;
    }
    bool active() {
        return window_->bridge().host() &&
               window_->bridge().host()->commands().extension_commands().contains(
                   "anvil.activation.activation-glob");
    }
    bool settled() {
        return window_->bridge().host()->state() == exthost::HostState::ready &&
               window_->bridge().host()->workspace_service().pending() == 0;
    }
};

} // namespace

TEST_F(WorkspaceContainsWindowTest, TheExtensionStartsForAFileInTheWorkspace) {
    if (!start("{}")) {
        GTEST_SKIP() << "needs ripgrep, Node.js and the VS Code checkout";
    }
    EXPECT_TRUE(wait_until([&] { return active(); }));
}

TEST_F(WorkspaceContainsWindowTest, TheSearchSettingsApplyFromTheStartAndAfterAnotherFolder) {
    if (!start(R"({"search.exclude": {"**/dist": true}})")) {
        GTEST_SKIP() << "needs ripgrep, Node.js and the VS Code checkout";
    }
    ASSERT_TRUE(wait_until([&] { return settled(); }));
    QTest::qWait(500);
    EXPECT_FALSE(active()) << "the only match is where search.exclude hides it";

    // The other folder has its match elsewhere; the new host searches it with the settings.
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    EXPECT_TRUE(wait_until([&] { return active(); }));
}

TEST_F(WorkspaceContainsWindowTest, AHostStartedAgainSearchesWithTheSettingsAsTheyAreThen) {
    if (!start(R"({"search.exclude": {"**/dist": true}})")) {
        GTEST_SKIP() << "needs ripgrep, Node.js and the VS Code checkout";
    }
    ASSERT_TRUE(wait_until([&] { return settled(); }));
    // The match of the other folder is in `sub`, which only the new setting leaves out.
    window_->change_setting("search.exclude", nlohmann::json{{"**/sub", true}});
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    ASSERT_TRUE(wait_until([&] { return settled(); }));
    QTest::qWait(500);
    EXPECT_FALSE(active());
}

namespace {

class LanguageActivationTest : public MainWindowTest {
protected:
    void SetUp() override {
        MainWindowTest::SetUp();
        extension_dirs_ = {ANVIL_ACTIVATION_LANGUAGE_EXTENSION,
                           ANVIL_ACTIVATION_LANGUAGE_CONTRIBUTION_EXTENSION};
    }
    bool active(const std::string& name) {
        return window_->bridge().host()->commands().extension_commands().contains(
            "anvil.activation." + name);
    }
    bool open(const std::string& name) {
        return window_->open_file(QString::fromStdString(write(name, "x").string()));
    }
};

} // namespace

TEST_F(LanguageActivationTest, OpeningAFileOfTheLanguageStartsTheExtensionsThatWaitForIt) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(open("notes.txt"));
    QTest::qWait(500);
    EXPECT_FALSE(active("activation-language"));
    EXPECT_FALSE(active("activation-language-contribution"));

    ASSERT_TRUE(open("a.fixture"));
    EXPECT_TRUE(wait_until([&] {
        return active("activation-language") && active("activation-language-contribution");
    }));
}

namespace {

class ExplorerIconWindowTest : public ExplorerWindowTest {
protected:
    void SetUp() override {
        ExplorerWindowTest::SetUp();
        const auto folder = scratch_ / "project";
        std::filesystem::create_directories(folder / "src");
        for (const auto& [name, text] : std::initializer_list<std::pair<const char*, const char*>>{
                 {"run", "#!/usr/bin/env python3\n"},
                 {"data.zzz", "x"},
                 {"main.py", "x"},
                 {"app.ts", "x"},
                 {"view.spec.ts", "x"},
                 {"Dockerfile", "x"},
                 {"README.md", "x"},
                 {"TODO.md", "x"},
                 {"package.json", "x"},
                 {"notes.txt", "x"}}) {
            EXPECT_TRUE(platform::write_file(folder / name, text).has_value());
        }
        workspace_ = *core::Workspace::open(folder);
        settings_file_ = write("settings.json", "{}");
    }

    // The glyph of the row of a file of the folder.
    std::optional<ui::SetiGlyph> glyph_of(const char* name) {
        const QModelIndex row = explorer_->model()->index_of(workspace_->folder / name);
        EXPECT_TRUE(row.isValid()) << name;
        return explorer_->file_icon(row);
    }
    // In the colors of the theme of the window, which is a dark one.
    static ui::SetiGlyph of(const char* language) {
        return ui::seti_icon(language).dark;
    }

    ui::ExplorerView* explorer_ = nullptr;
};

} // namespace

TEST_F(ExplorerIconWindowTest, AFileHasTheIconOfTheLanguageThatItsPathGives) {
    create_window();
    explorer_ = show_explorer();
    EXPECT_EQ(glyph_of("main.py"), of("python"));
    EXPECT_EQ(glyph_of("app.ts"), of("typescript"));
    EXPECT_EQ(glyph_of("data.zzz"), ui::seti_default_icon().dark);
    EXPECT_EQ(glyph_of("src"), std::nullopt);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->resize(700, 420);
        QApplication::processEvents();
        window_->grab().save(QString::fromUtf8(directory) + "/explorer_icons_dark.png");
        window_->commands().execute("workbench.action.selectTheme");
        ui::QuickPick* pick = window_->command_palette();
        QTest::keyClicks(pick->filter_field(), "Light 2026");
        QTest::keyClick(pick->filter_field(), Qt::Key_Return);
        QApplication::processEvents();
        window_->grab().save(QString::fromUtf8(directory) + "/explorer_icons_light.png");
    }
}

TEST_F(ExplorerIconWindowTest, AnOpenDocumentGivesItsFileTheIconOfItsLanguage) {
    create_window();
    explorer_ = show_explorer();
    // Only the first line says what the script is, which is read when the file is opened.
    ASSERT_EQ(glyph_of("run"), ui::seti_default_icon().dark);
    ASSERT_TRUE(window_->open_file(QString::fromStdString((workspace_->folder / "run").string())));
    EXPECT_EQ(glyph_of("run"), of("python"));

    window_->commands().execute("workbench.action.editor.changeLanguageMode");
    ui::QuickPick* pick = window_->command_palette();
    QTest::keyClicks(pick->filter_field(), "typescript");
    QTest::keyClick(pick->filter_field(), Qt::Key_Return);
    QApplication::processEvents();
    EXPECT_EQ(glyph_of("run"), of("typescript"));

    // Closed, the file is again what its path says it is.
    ASSERT_TRUE(window_->commands().execute("workbench.action.closeActiveEditor"));
    EXPECT_EQ(glyph_of("run"), ui::seti_default_icon().dark);
}

TEST_F(ExplorerIconWindowTest, APlainTextDocumentLeavesItsFileTheIconOfItsPath) {
    create_window();
    explorer_ = show_explorer();
    ASSERT_TRUE(
        window_->open_file(QString::fromStdString((workspace_->folder / "main.py").string())));
    window_->commands().execute("workbench.action.editor.changeLanguageMode");
    ui::QuickPick* pick = window_->command_palette();
    QTest::keyClicks(pick->filter_field(), "plaintext");
    QTest::keyClick(pick->filter_field(), Qt::Key_Return);
    QApplication::processEvents();
    ASSERT_EQ(label_text("Plain Text"), "Plain Text");
    // As in VS Code, which asks the path when the document says no more than plain text.
    EXPECT_EQ(glyph_of("main.py"), of("python"));
}

TEST_F(ExplorerIconWindowTest, AChangeOfTheFileAssociationsPaintsTheIconsAgain) {
    create_window();
    explorer_ = show_explorer();
    ASSERT_EQ(glyph_of("data.zzz"), ui::seti_default_icon().dark);
    struct Paints : QObject {
        int count = 0;
        bool eventFilter(QObject*, QEvent* event) override {
            count += event->type() == QEvent::Paint ? 1 : 0;
            return false;
        }
    } paints;
    QTest::qWait(200);
    explorer_->tree()->viewport()->installEventFilter(&paints);
    write("settings.json", R"({"files.associations": {"*.zzz": "python"}})");
    ASSERT_TRUE(wait_until([&] { return glyph_of("data.zzz") == of("python"); }));
    EXPECT_TRUE(wait_until([&] { return paints.count > 0; }));
    explorer_->tree()->viewport()->removeEventFilter(&paints);
}

namespace {

class FileIconWindowTest : public QuickOpenWindowTest {
protected:
    void SetUp() override {
        QuickOpenWindowTest::SetUp();
        for (const char* name : {"main.py", "readme", "data.zzz"}) {
            EXPECT_TRUE(platform::write_file(project() / name, "x").has_value());
        }
        files_ = {"main.py", "readme", "data.zzz", "src/main.cpp"};
        settings_file_ = write("settings.json", "{}");
    }
    // The icon of the tab with the title.
    std::optional<ui::SetiIcon> tab_icon(const char* title) {
        const ui::TabStrip* tabs = window_->tab_strip();
        for (int i = 0; i < tabs->count(); ++i) {
            if (tabs->tab(i).title == QLatin1String(title)) {
                return tabs->tab(i).icon;
            }
        }
        ADD_FAILURE() << "no tab " << title;
        return std::nullopt;
    }
    ui::ExplorerView* explorer_view() {
        window_->sidebar()->activate("workbench.view.explorer");
        QApplication::processEvents();
        return qobject_cast<ui::ExplorerView*>(
            window_->sidebar()->container_widget("workbench.view.explorer"));
    }
    void change_language(const char* id) {
        ASSERT_TRUE(window_->commands().execute("workbench.action.editor.changeLanguageMode"));
        QTest::keyClicks(window_->command_palette()->filter_field(), id);
        QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Return);
        QApplication::processEvents();
    }
    // The dark glyph of the icon of each row that shows, by its label.
    std::map<std::string, char16_t> row_icons() {
        std::map<std::string, char16_t> icons;
        for (const std::size_t item : pick()->shown_items()) {
            const ui::QuickPickItem& row = pick()->items()[item];
            EXPECT_TRUE(row.icon) << row.label.toStdString();
            if (row.icon) {
                EXPECT_EQ(row.icon->font_family, ui::seti_font_family());
                icons[row.label.toStdString()] = row.icon->dark.code;
            }
        }
        return icons;
    }
};

} // namespace

TEST_F(FileIconWindowTest, EachTabHasTheIconOfItsFileAlsoAnUntitledOne) {
    create_active_window();
    EXPECT_EQ(tab_icon("Untitled-1"), ui::seti_default_icon());
    ASSERT_TRUE(open("main.py"));
    ASSERT_TRUE(open("readme"));
    ASSERT_TRUE(open("data.zzz"));
    EXPECT_EQ(tab_icon("main.py"), ui::seti_icon("python"));
    EXPECT_EQ(tab_icon("readme"), ui::seti_file_icon("readme", ""));
    EXPECT_EQ(tab_icon("data.zzz"), ui::seti_default_icon());
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        ASSERT_TRUE(open("src/main.cpp"));
        window_->resize(900, 360);
        ASSERT_NE(explorer_view(), nullptr);
        QTest::qWait(300);
        window_->grab().save(QString::fromUtf8(directory) + "/tab_icons.png");
        go_to_file();
        filter("a");
        window_->grab().save(QString::fromUtf8(directory) + "/go_to_file_icons.png");
    }
}

TEST_F(FileIconWindowTest, TheIconOfATabFollowsItsLanguage) {
    create_active_window();
    ASSERT_TRUE(window_->commands().execute("workbench.action.files.newUntitledFile"));
    const std::string untitled =
        window_->tab_strip()->tab(window_->tab_strip()->current_index()).title.toStdString();
    change_language("python");
    EXPECT_EQ(tab_icon(untitled.c_str()), ui::seti_icon("python"));
    change_language("typescript");
    EXPECT_EQ(tab_icon(untitled.c_str()), ui::seti_icon("typescript"));

    ASSERT_TRUE(open("data.zzz"));
    write("settings.json", R"({"files.associations": {"*.zzz": "python"}})");
    EXPECT_TRUE(wait_until([&] { return tab_icon("data.zzz") == ui::seti_icon("python"); }));
    // The language that was chosen stays, and so does its icon.
    EXPECT_EQ(tab_icon(untitled.c_str()), ui::seti_icon("typescript"));
}

TEST_F(FileIconWindowTest, AutoDetectGivesTheTabTheIconOfThePathAgain) {
    create_active_window();
    ASSERT_TRUE(open("main.py"));
    change_language("typescript");
    ASSERT_EQ(tab_icon("main.py"), ui::seti_icon("typescript"));
    ASSERT_TRUE(window_->commands().execute("workbench.action.editor.changeLanguageMode"));
    // The first entry is Auto Detect.
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Return);
    QApplication::processEvents();
    EXPECT_EQ(tab_icon("main.py"), ui::seti_icon("python"));
}

TEST_F(FileIconWindowTest, ARenamedFileHasTheIconOfItsNewNameInItsTab) {
    create_active_window();
    ASSERT_TRUE(open("data.zzz"));
    ui::ExplorerView* explorer = explorer_view();
    ASSERT_NE(explorer, nullptr);
    ASSERT_TRUE(wait_until([&] {
        return explorer->model()->index_of(window_->workspace()->folder / "data.zzz").isValid();
    }));
    explorer->tree()->setCurrentIndex(
        explorer->model()->index_of(window_->workspace()->folder / "data.zzz"));
    explorer->rename_selected();
    ASSERT_TRUE(explorer->is_editing());
    explorer->name_editor()->setText("data.py");
    QTest::keyClick(explorer->name_editor(), Qt::Key_Return);
    QApplication::processEvents();
    EXPECT_EQ(tab_icon("data.py"), ui::seti_icon("python"));
}

TEST_F(FileIconWindowTest, EachFileOfGoToFileHasItsIcon) {
    create_active_window();
    ASSERT_TRUE(open("main.py"));
    ASSERT_TRUE(open("readme"));
    go_to_file();
    // With no filter, the files that were shown.
    EXPECT_EQ(row_icons(), (std::map<std::string, char16_t>{
                               {"main.py", ui::seti_icon("python").dark.code},
                               {"readme", ui::seti_file_icon("readme", "").dark.code},
                           }));
    filter("a");
    const std::map<std::string, char16_t> found = row_icons();
    EXPECT_EQ(found.at("data.zzz"), ui::seti_default_icon().dark.code);
    EXPECT_EQ(found.at("main.cpp"), ui::seti_icon("cpp").dark.code);
}

namespace {

class ReopenFolderTest : public WindowStateTest {
protected:
    // A window on the folder, closed by the user.
    void leave(const std::string& name) {
        workspace_ = folder(name);
        create_window();
        close_window();
        workspace_.reset();
    }
    // The name of the folder of a window started without one, or nothing.
    std::string reopened(const std::string& settings = "{}") {
        settings_file_ = write("settings.json", settings);
        reopen_folder_ = true;
        create_window();
        const std::string name = window_->workspace() ? window_->workspace()->name : std::string();
        window_.reset();
        reopen_folder_ = false;
        return name;
    }
};

} // namespace

TEST_F(ReopenFolderTest, TheFolderOfTheWindowClosedLastIsOpenedWithItsState) {
    std::filesystem::create_directories(scratch_ / "first" / "src");
    write("first/src/main.cpp", "int main() {}\n");
    write_workspace_state("first",
                          R"({"layout.panel.visible": true, "explorer.expandedFolders": ["src"]})");
    leave("second");
    leave("first");

    reopen_folder_ = true;
    create_window();
    ASSERT_TRUE(window_->workspace().has_value());
    EXPECT_EQ(*window_->workspace(), folder("first"));
    EXPECT_TRUE(window_->windowTitle().contains("first")) << window_->windowTitle().toStdString();
    EXPECT_TRUE(panel_shown());
    auto* explorer = qobject_cast<ui::ExplorerView*>(
        window_->sidebar()->container_widget("workbench.view.explorer"));
    ASSERT_NE(explorer, nullptr);
    EXPECT_EQ(explorer->folder_name(), "first");
    EXPECT_TRUE(wait_until(
        [&] { return explorer->expanded_folders() == std::vector<std::string>{"src"}; }));

    // What the window saves goes to the folder's state.
    window_->workbench()->set_visible(ui::Part::panel, false);
    close_window();
    EXPECT_EQ(workspace_state("first").at("layout.panel.visible"), false);
}

TEST_F(ReopenFolderTest, AFolderOpenedOrClosedInTheWindowIsWhatCounts) {
    std::filesystem::create_directories(scratch_ / "second");
    workspace_ = folder("first");
    create_window();
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    close_window();
    workspace_.reset();
    EXPECT_EQ(reopened(), "second");

    leave("first");
    create_window();
    close_window();
    EXPECT_EQ(reopened(), "");
}

TEST_F(ReopenFolderTest, TheWindowClosedLastCountsAlsoWithTheFolderItStartedWith) {
    leave("first");
    workspace_ = folder("first");
    create_window();
    // Another window on another folder is closed while this one is open.
    std::filesystem::create_directories(scratch_ / "second");
    workbench::StateStore other(state_directory_, std::nullopt, logger_);
    other.set(workbench::StateScope::global, "window.lastFolder", folder("second").folder.string());
    ASSERT_TRUE(other.flush().has_value());
    close_window();
    workspace_.reset();
    EXPECT_EQ(reopened(), "first");
}

TEST_F(ReopenFolderTest, WithoutAFolderToReopenTheWindowStartsWithNone) {
    EXPECT_EQ(reopened(), "");

    leave("first");
    std::filesystem::remove_all(scratch_ / "first");
    EXPECT_EQ(reopened(), "");
    EXPECT_TRUE(logger_->contains(core::LogLevel::warning, "first", "state"));
}

TEST_F(ReopenFolderTest, AWindowAskedToBeEmptyOrForAFolderDoesNotReopen) {
    leave("first");
    // As for `--new-window`, which leaves `reopen_folder` off.
    create_window();
    EXPECT_FALSE(window_->workspace().has_value());
    window_.reset();

    std::filesystem::create_directories(scratch_ / "second");
    workspace_ = folder("second");
    EXPECT_EQ(reopened(), "second");
}

TEST_F(ReopenFolderTest, TheSettingSaysWhetherTheFolderIsReopened) {
    leave("first");
    const auto with = [](const char* value) {
        return std::string(R"j({"window.restoreWindows": ")j") + value + "\"}";
    };
    for (const char* value : {"all", "folders", "one", "preserve", "sometimes"}) {
        EXPECT_EQ(reopened(with(value)), "first") << value;
    }
    EXPECT_EQ(reopened(with("none")), "");

    opens_files_ = true;
    for (const char* value : {"all", "folders", "one", "none"}) {
        EXPECT_EQ(reopened(with(value)), "") << value;
    }
    EXPECT_EQ(reopened(with("preserve")), "first");
}

TEST_F(MainWindowTest, SelectedTextCanBeReadInTheHighContrastThemes) {
    create_window();
    window_->resize(600, 300);
    window_->show();
    QApplication::processEvents();
    type("MMMMMMMM");
    window_->view()->select_range({0, 8});
    const std::pair<const char*, std::pair<QColor, QColor>> themes[] = {
        {"Dark High Contrast", {QColor("#ffffff"), QColor("#000000")}},
        {"Light High Contrast", {QColor("#0f4a85"), QColor("#ffffff")}}};
    for (const auto& [theme, colors] : themes) {
        SCOPED_TRACE(theme);
        const auto [background, text] = colors;
        window_->change_setting("workbench.colorTheme", theme, "Theme");
        QApplication::processEvents();
        const QImage image = window_->view()->viewport()->grab().toImage();
        const QRect first = window_->view()->cursor_rect(0);
        int of_background = 0;
        int of_text = 0;
        for (int x = first.x() + 1; x < window_->view()->cursor_rect(8).x() - 1; ++x) {
            for (int y = first.y(); y < first.y() + window_->view()->line_height(); ++y) {
                const QColor found = image.pixelColor(x, y);
                of_background += found == background ? 1 : 0;
                // Near, since smoothing by subpixel colors the edges of a stroke.
                of_text += std::abs(found.red() - text.red()) < 80 &&
                                   std::abs(found.green() - text.green()) < 80 &&
                                   std::abs(found.blue() - text.blue()) < 80
                               ? 1
                               : 0;
            }
        }
        EXPECT_GT(of_background, 100);
        EXPECT_GT(of_text, 50);
        if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
            window_->grab().save(QString::fromUtf8(directory) + "/selection_" +
                                 QString(theme).replace(' ', '_') + ".png");
        }
    }
}

namespace {

class RestoreEditorsTest : public WindowStateTest {
protected:
    RestoreEditorsTest() {
        untitled_if_empty_ = false;
    }
    // A file of the folder.
    std::string file(const std::string& name, const std::string& text = "text") {
        return write(name, text).string();
    }
    void open(const std::string& path) {
        ASSERT_TRUE(window_->open_file(QString::fromStdString(path)));
    }
    // Whether the saved editors of `first` name `text`.
    bool saved_editors_name(const std::string& text) {
        const nlohmann::json state = workspace_state("first");
        return state.contains("editor.layout") &&
               state["editor.layout"].dump().find(text) != std::string::npos;
    }
    // The group widgets that exist, once those that were let go are deleted.
    std::size_t group_widgets() {
        QApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
        return static_cast<std::size_t>(
            window_->editor_area()->findChildren<ui::EditorGroupWidget*>().size());
    }
    // The titles of the tabs of each group, with `*` after the active one of a group.
    std::vector<std::vector<std::string>> groups() {
        std::vector<std::vector<std::string>> result;
        for (const auto id : window_->editor_layout().group_ids()) {
            const ui::TabStrip* tabs = window_->editor_area()->group(id)->tabs();
            std::vector<std::string> titles;
            for (int i = 0; i < tabs->count(); ++i) {
                titles.push_back(tabs->tab(i).title.toStdString() +
                                 (i == tabs->current_index() ? "*" : ""));
            }
            result.push_back(titles);
        }
        return result;
    }
    using Groups = std::vector<std::vector<std::string>>;
    // One group without a tab.
    const Groups no_editor{std::vector<std::string>{}};
    // A window on the folder `first`, with the files open, closed by the user.
    void leave(const std::vector<std::string>& paths) {
        workspace_ = folder("first");
        create_window();
        for (const std::string& path : paths) {
            open(path);
        }
        close_window();
    }
    Groups restarted() {
        create_window();
        const Groups found = groups();
        close_window();
        return found;
    }
};

} // namespace

TEST_F(RestoreEditorsTest, ThePinnedTabsAreRestoredAsPinned) {
    const std::string a = file("first/a.txt", "alpha");
    const std::string b = file("first/b.txt", "beta");
    const std::string c = file("first/c.txt", "gamma");
    workspace_ = folder("first");
    create_window();
    open(a);
    open(b);
    open(c);
    ASSERT_TRUE(window_->commands().execute("workbench.action.pinEditor"));
    close_window();

    create_window();
    const workbench::EditorGroup* group =
        window_->editor_layout().group(window_->editor_layout().focused());
    ASSERT_EQ(group->tabs.size(), 3U);
    EXPECT_EQ(group->pinned, 1U);
    EXPECT_EQ(group->tabs[0].file_path()->filename().string(), "c.txt");
    EXPECT_TRUE(window_->tab_strip()->tab(0).pinned);
    EXPECT_FALSE(window_->tab_strip()->tab(1).pinned);
}

namespace {

class PinnedTabsTest : public MainWindowTest {
protected:
    PinnedTabsTest() {
        untitled_if_empty_ = false;
    }
    void start(const std::string& settings = "{}") {
        settings_file_ = write("settings.json", settings);
        create_window();
        for (const char* name : {"a.txt", "b.txt", "c.txt"}) {
            ASSERT_TRUE(window_->open_file(QString::fromStdString(write(name, name).string())));
        }
    }
    const workbench::EditorGroup& group() const {
        return *window_->editor_layout().group(window_->editor_layout().focused());
    }
    std::vector<std::string> tabs() const {
        std::vector<std::string> names;
        for (const core::Uri& uri : group().tabs) {
            names.push_back(uri.file_path()->filename().string());
        }
        return names;
    }
    std::string active() const {
        return group().tabs[*group().active].file_path()->filename().string();
    }
    void execute(const char* command) {
        ASSERT_TRUE(window_->commands().execute(command)) << command;
        QApplication::processEvents();
    }
    void pin(std::size_t index) {
        window_->editor_layout().pin(group().id, index);
    }
    void middle_click(int index) {
        const QPoint at = window_->tab_strip()->tab_rect(index).center();
        send_mouse(QEvent::MouseButtonPress, at, Qt::MiddleButton, Qt::MiddleButton);
        send_mouse(QEvent::MouseButtonRelease, at, Qt::MiddleButton, Qt::NoButton);
    }
};

} // namespace

TEST_F(PinnedTabsTest, ThePinAndUnpinCommandsActOnTheActiveTab) {
    start();
    execute("workbench.action.pinEditor");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"c.txt", "a.txt", "b.txt"}));
    EXPECT_EQ(group().pinned, 1U);
    EXPECT_TRUE(window_->tab_strip()->tab(0).pinned);
    EXPECT_FALSE(window_->tab_strip()->tab(1).pinned);
    EXPECT_EQ(active(), "c.txt");

    execute("workbench.action.unpinEditor");
    EXPECT_EQ(group().pinned, 0U);
    EXPECT_FALSE(window_->tab_strip()->tab(0).pinned);
}

TEST_F(PinnedTabsTest, TheTabMenuPinsAndUnpinsATab) {
    start();
    choose_from_tab_menu(1, "Pin");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"b.txt", "a.txt", "c.txt"}));
    EXPECT_EQ(group().pinned, 1U);
    choose_from_tab_menu(0, "Unpin");
    EXPECT_EQ(group().pinned, 0U);
}

TEST_F(PinnedTabsTest, ClickingThePinOfAPinnedTabUnpinsIt) {
    start();
    pin(0);
    ASSERT_EQ(group().pinned, 1U);
    EXPECT_TRUE(window_->tab_strip()->tab(0).pinned);
    click_close_button(0);
    EXPECT_EQ(group().pinned, 0U);
    EXPECT_FALSE(window_->tab_strip()->tab(0).pinned);
    EXPECT_EQ(tabs().size(), 3U);
}

TEST_F(PinnedTabsTest, ANewFileOpensAfterThePinnedTabs) {
    start();
    pin(2);
    pin(2);
    window_->editor_layout().activate(group().id, 0);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("d.txt", "d").string())));
    EXPECT_EQ(tabs(), (std::vector<std::string>{"c.txt", "b.txt", "d.txt", "a.txt"}));
}

TEST_F(PinnedTabsTest, CloseEditorLeavesAPinnedTabOpenAndShowsTheTabUsedBefore) {
    start();
    pin(2);
    ASSERT_EQ(tabs(), (std::vector<std::string>{"c.txt", "a.txt", "b.txt"}));
    ASSERT_EQ(active(), "c.txt");
    execute("workbench.action.closeActiveEditor");
    EXPECT_EQ(tabs().size(), 3U);
    EXPECT_EQ(active(), "b.txt");
}

TEST_F(PinnedTabsTest, CloseEditorOfAPinnedTabDoesNothingWhenEveryTabIsPinned) {
    start();
    for (int i = 0; i < 3; ++i) {
        pin(2);
    }
    execute("workbench.action.closeActiveEditor");
    EXPECT_EQ(tabs().size(), 3U);
}

TEST_F(PinnedTabsTest, CloseEditorOfAPinnedTabShowsATabOfAnotherGroupWhenThisGroupHasNoOtherTab) {
    start();
    const auto first = group().id;
    execute("workbench.action.splitEditorRight");
    const auto second = group().id;
    ASSERT_NE(first, second);
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("d.txt", "d").string())));
    pin(group().tabs.size() - 1);
    ASSERT_TRUE(group().is_pinned(*group().active));
    execute("workbench.action.closeActiveEditor");
    EXPECT_EQ(window_->editor_layout().focused(), first);
    EXPECT_EQ(group().tabs[*group().active].file_path()->filename().string(), "c.txt");
    EXPECT_EQ(window_->editor_layout().group(second)->tabs.size(), 1U);
}

TEST_F(PinnedTabsTest, CloseEditorClosesAPinnedTabWhenTheSettingDoesNotPreventItByKeyboard) {
    for (const char* mode : {"mouse", "never"}) {
        SCOPED_TRACE(mode);
        window_.reset();
        start(std::string(R"({"workbench.editor.preventPinnedEditorClose": ")") + mode + "\"}");
        pin(2);
        execute("workbench.action.closeActiveEditor");
        EXPECT_EQ(tabs().size(), 2U);
    }
}

TEST_F(PinnedTabsTest, CloseEditorKeepsAPinnedTabWhenTheSettingPreventsItByKeyboard) {
    for (const char* mode : {"keyboard", "keyboardAndMouse"}) {
        SCOPED_TRACE(mode);
        window_.reset();
        start(std::string(R"({"workbench.editor.preventPinnedEditorClose": ")") + mode + "\"}");
        pin(2);
        execute("workbench.action.closeActiveEditor");
        EXPECT_EQ(tabs().size(), 3U);
    }
}

TEST_F(PinnedTabsTest, AMiddleClickLeavesAPinnedTabOpenUnlessTheSettingAllowsClosingItByMouse) {
    start();
    pin(1);
    middle_click(0);
    EXPECT_EQ(tabs().size(), 3U);
    window_.reset();
    start(R"({"workbench.editor.preventPinnedEditorClose": "keyboard"})");
    pin(1);
    middle_click(0);
    EXPECT_EQ(tabs().size(), 2U);
}

TEST_F(PinnedTabsTest, AMiddleClickClosesAPinnedTabWhenTheSettingIsNever) {
    start(R"({"workbench.editor.preventPinnedEditorClose": "never"})");
    pin(1);
    middle_click(0);
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "c.txt"}));
}

TEST_F(PinnedTabsTest, AMiddleClickStillClosesATabThatIsNotPinned) {
    start();
    pin(0);
    middle_click(2);
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "b.txt"}));
}

TEST_F(PinnedTabsTest, TheMenuClosesAPinnedTabWhateverTheSetting) {
    start();
    pin(1);
    choose_from_tab_menu(0, "Close");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "c.txt"}));
}

TEST_F(PinnedTabsTest, CloseOthersClosesOnlyTheTabsThatAreNotPinned) {
    start();
    pin(0);
    ASSERT_EQ(tabs(), (std::vector<std::string>{"a.txt", "b.txt", "c.txt"}));
    choose_from_tab_menu(1, "Close Others");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "b.txt"}));
    EXPECT_EQ(group().pinned, 1U);
}

TEST_F(PinnedTabsTest, CloseOthersOfAPinnedTabLeavesItAndTheOtherPinnedTabsOpen) {
    start();
    pin(2);
    pin(1);
    ASSERT_EQ(tabs(), (std::vector<std::string>{"c.txt", "a.txt", "b.txt"}));
    choose_from_tab_menu(0, "Close Others");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"c.txt", "a.txt"}));
    EXPECT_EQ(group().pinned, 2U);
}

TEST_F(PinnedTabsTest, DraggingATabAmongThePinnedTabsPinsItAndDraggingPastThemUnpinsIt) {
    start();
    pin(2);
    ASSERT_EQ(tabs(), (std::vector<std::string>{"c.txt", "a.txt", "b.txt"}));
    drag_tab(1, 0);
    EXPECT_EQ(tabs(), (std::vector<std::string>{"a.txt", "c.txt", "b.txt"}));
    EXPECT_EQ(group().pinned, 2U);
    EXPECT_TRUE(window_->tab_strip()->tab(0).pinned);
    EXPECT_TRUE(window_->tab_strip()->tab(1).pinned);
    EXPECT_FALSE(window_->tab_strip()->tab(2).pinned);

    drag_tab(0, 2);
    EXPECT_EQ(tabs(), (std::vector<std::string>{"c.txt", "b.txt", "a.txt"}));
    EXPECT_EQ(group().pinned, 1U);
    EXPECT_TRUE(window_->tab_strip()->tab(0).pinned);
    EXPECT_FALSE(window_->tab_strip()->tab(1).pinned);
    EXPECT_FALSE(window_->tab_strip()->tab(2).pinned);
}

TEST_F(PinnedTabsTest, CloseToTheRightLeavesThePinnedTabsOpen) {
    start();
    pin(2);
    ASSERT_EQ(tabs(), (std::vector<std::string>{"c.txt", "a.txt", "b.txt"}));
    choose_from_tab_menu(1, "Close to the Right");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"c.txt", "a.txt"}));
    choose_from_tab_menu(0, "Close to the Right");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"c.txt"}));
}

TEST_F(PinnedTabsTest, CloseSavedLeavesThePinnedTabsOpen) {
    start();
    pin(1);
    choose_from_tab_menu(0, "Close Saved");
    EXPECT_EQ(tabs(), (std::vector<std::string>{"b.txt"}));
    EXPECT_EQ(group().pinned, 1U);
}

TEST_F(RestoreEditorsTest, ThePreviewTabIsRestoredAsAPreview) {
    const std::string a = file("first/a.txt", "alpha");
    const std::string b = file("first/b.txt", "beta");
    workspace_ = folder("first");
    create_window();
    open(a);
    ASSERT_TRUE(window_->preview_file(QString::fromStdString(b)));
    ASSERT_TRUE(window_->editor_layout().group(window_->editor_layout().focused())->preview);
    close_window();

    create_window();
    const workbench::EditorGroup* group =
        window_->editor_layout().group(window_->editor_layout().focused());
    ASSERT_EQ(group->tabs.size(), 2U);
    ASSERT_TRUE(group->preview);
    EXPECT_EQ(group->preview->file_path()->filename().string(), "b.txt");
    EXPECT_TRUE(window_->tab_strip()->tab(1).preview);
    EXPECT_FALSE(window_->tab_strip()->tab(0).preview);
}

TEST_F(RestoreEditorsTest, AStartShowsTheGroupsAndTabsThatTheWindowWasClosedWith) {
    const std::string a = file("first/a.txt", "alpha");
    const std::string b = file("first/b.txt", "beta");
    const std::string c = file("first/c.txt", "gamma");
    workspace_ = folder("first");
    settings_file_ = write("settings.json", R"({"editor.fontSize": 28})");
    create_window();
    window_->resize(1000, 600);
    window_->show();
    open(a);
    open(b);
    ASSERT_TRUE(window_->commands().execute("workbench.action.splitEditorRight"));
    open(c);
    window_->tab_strip()->set_current_index(0);
    const auto left = window_->editor_layout().group_ids().front();
    ASSERT_TRUE(window_->editor_layout().set_ratios({}, {0.3, 0.7}));
    window_->editor_layout().focus(left);
    window_->editor_layout().activate(left, 0);
    QApplication::processEvents();
    const Groups before = groups();
    const int line_height = window_->view()->line_height();
    close_window();

    create_window();
    EXPECT_EQ(groups(), before);
    EXPECT_EQ(before.front(), (std::vector<std::string>{"a.txt*", "b.txt"}));
    EXPECT_EQ(window_->editor_layout().focused(), window_->editor_layout().group_ids().front());
    EXPECT_EQ(window_->editor_layout().root().ratios, (std::vector<double>{0.3, 0.7}));
    EXPECT_EQ(current_text(), "alpha");
    // A restored group has the settings that a split group has.
    for (auto* group : window_->editor_area()->groups()) {
        EXPECT_EQ(group->view()->line_height(), line_height);
    }
    window_->resize(1000, 600);
    window_->show();
    window_->activateWindow();
    QApplication::processEvents();
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/restored_editors.png");
    }
}

TEST_F(RestoreEditorsTest, TheWindowWithoutAFolderHasItsOwnEditors) {
    const std::string loose = file("loose.txt");
    leave({file("first/a.txt")});
    workspace_.reset();
    create_window();
    EXPECT_EQ(groups(), no_editor);
    open(loose);
    close_window();
    EXPECT_EQ(restarted(), (Groups{{"loose.txt*"}}));
    workspace_ = folder("first");
    EXPECT_EQ(restarted(), (Groups{{"a.txt*"}}));
}

TEST_F(RestoreEditorsTest, UntitledDocumentsDoNotComeBackAndTheirGroupGoes) {
    workspace_ = folder("first");
    create_window();
    new_untitled();
    open(file("first/a.txt"));
    ASSERT_TRUE(window_->commands().execute("workbench.action.splitEditorRight"));
    new_untitled();
    ASSERT_EQ(groups(), (Groups{{"Untitled-1", "a.txt*"}, {"Untitled-2*"}}));
    close_window();
    EXPECT_TRUE(saved_editors_name("a.txt"));
    EXPECT_FALSE(saved_editors_name("Untitled"));
    EXPECT_EQ(restarted(), (Groups{{"a.txt*"}}));
}

TEST_F(RestoreEditorsTest, AFileThatIsGoneOrIsNoTextIsLeftOutWithoutADialog) {
    const std::string a = file("first/a.txt");
    const std::string b = file("first/b.txt");
    const std::string c = file("first/c.txt");
    leave({a, b, c});
    std::filesystem::remove(b);
    ASSERT_TRUE(platform::write_file(c, "\xff\xfe\x00 not text").has_value());
    create_window();
    EXPECT_EQ(groups(), (Groups{{"a.txt*"}}));
    EXPECT_EQ(QApplication::activeModalWidget(), nullptr);
    EXPECT_TRUE(logger_->contains(core::LogLevel::warning, "b.txt", "state"));
    EXPECT_TRUE(logger_->contains(core::LogLevel::warning, "c.txt", "state"));
    close_window();

    std::filesystem::remove(a);
    EXPECT_EQ(restarted(), no_editor);
}

TEST_F(RestoreEditorsTest, DamagedStateGivesWhatAStartShows) {
    workspace_ = folder("first");
    for (const char* damaged :
         {R"({"editor.layout": 7})", R"({"editor.layout": {"version": 99}})",
          R"({"editor.layout": {"version": 1, "focused": 1, "next_group_id": 2, "root": []}})"}) {
        SCOPED_TRACE(damaged);
        write_workspace_state("first", damaged);
        EXPECT_EQ(restarted(), no_editor);
        EXPECT_TRUE(logger_->contains(core::LogLevel::warning, "editor layout", "state"));
    }
}

TEST_F(RestoreEditorsTest, FilesNamedAtTheStartAreWhatOpensUnlessPreserveAsksForBoth) {
    const std::string a = file("first/a.txt");
    const std::string named = file("named.txt");
    leave({a});
    opens_files_ = true;
    settings_file_ = write("settings.json", R"({"window.restoreWindows": "preserve"})");
    create_window();
    open(named);
    EXPECT_EQ(groups(), (Groups{{"a.txt", "named.txt*"}}));
    ASSERT_TRUE(window_->close_document(0));
    close_window();

    settings_file_ = write("settings.json", "{}");
    opens_files_ = false;
    leave({a});
    opens_files_ = true;
    create_window();
    EXPECT_EQ(groups(), no_editor);
    open(named);
    close_window();
    // What was named has replaced what was saved.
    opens_files_ = false;
    EXPECT_EQ(restarted(), (Groups{{"named.txt*"}}));
}

TEST_F(RestoreEditorsTest, AnEmptyWindowThatWasAskedForRestoresNothingButAFolderDoes) {
    workspace_.reset();
    create_window();
    open(file("loose.txt"));
    close_window();
    leave({file("first/a.txt")});

    empty_window_ = true;
    EXPECT_EQ(restarted(), (Groups{{"a.txt*"}}));
    workspace_.reset();
    EXPECT_EQ(restarted(), no_editor);
}

TEST_F(RestoreEditorsTest, TheSettingTurnsRestoringOff) {
    leave({file("first/a.txt")});
    settings_file_ = write("settings.json", R"({"workbench.editor.restoreEditors": false})");
    create_window();
    EXPECT_EQ(groups(), no_editor);
}

TEST_F(RestoreEditorsTest, ChangingTheFolderShowsTheEditorsOfTheOneEntered) {
    const std::string a = file("first/a.txt");
    file("second/b.txt");
    leave({a});
    workspace_ = folder("second");
    create_window();
    open(file("second/b.txt"));
    close_window();

    workspace_ = folder("first");
    list_files_ = [](const std::filesystem::path&,
                     const core::FileSearchOptions&) -> ui::FileSourceFactory {
        return []() -> std::expected<std::unique_ptr<ui::FileSource>, Error> {
            return std::make_unique<ListedFiles>(std::vector<std::string>{}, std::nullopt);
        };
    };
    create_window();
    window_->show();
    open(file("first/other.txt"));
    ASSERT_TRUE(window_->commands().execute("workbench.action.splitEditorRight"));
    open(file("first/third.txt"));
    // A closed editor, which could be opened again.
    open(file("first/closed.txt"));
    ASSERT_TRUE(window_->close_document(1));
    const Groups first = groups();
    ASSERT_EQ(first, (Groups{{"a.txt", "other.txt*"}, {"third.txt*"}}));
    QApplication::processEvents();
    ASSERT_TRUE(window_->navigation_history().can_go_back());
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    EXPECT_EQ(groups(), (Groups{{"b.txt*"}}));
    EXPECT_EQ(window_->open_document_count(), 1u);
    EXPECT_EQ(window_->editor_area()->groups().size(), 1u);
    QApplication::processEvents();
    // Nothing of the folder left is led back to.
    EXPECT_FALSE(window_->navigation_history().can_go_back());
    window_->commands().execute("workbench.action.reopenClosedEditor");
    EXPECT_EQ(groups(), (Groups{{"b.txt*"}}));
    // Nor does Go to File offer what was shown there, with a listing, which makes it offer files
    // that are closed too.
    ASSERT_TRUE(window_->commands().execute("workbench.action.quickOpen"));
    std::vector<QString> offered;
    for (const std::size_t item : window_->command_palette()->shown_items()) {
        offered.push_back(window_->command_palette()->items()[item].label);
    }
    EXPECT_EQ(offered, (std::vector<QString>{"b.txt"}));
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Escape);

    window_->close_folder();
    EXPECT_EQ(groups(), no_editor);
    ASSERT_TRUE(window_->open_folder(scratch_ / "first"));
    EXPECT_EQ(groups(), first);
}

TEST_F(RestoreEditorsTest, CancellingAtAnUnsavedDocumentKeepsTheFolderAndTheEditors) {
    const std::string a = file("first/a.txt", "alpha");
    workspace_ = folder("first");
    create_window(false, true);
    open(a);
    type("x");
    const Groups before = groups();
    for (const bool closing : {false, true}) {
        SCOPED_TRACE(closing);
        answer_next_prompt(QMessageBox::Cancel);
        if (closing) {
            window_->close_folder();
        } else {
            EXPECT_FALSE(window_->open_folder(scratch_ / "second"));
        }
        EXPECT_TRUE(prompt_shown_);
        ASSERT_TRUE(window_->workspace().has_value());
        EXPECT_EQ(window_->workspace()->name, "first");
        EXPECT_EQ(groups(), before);
        EXPECT_TRUE(window_->current_document()->is_dirty());
    }

    answer_next_prompt(QMessageBox::Save);
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    EXPECT_EQ(platform::read_file(a), "xalpha");
    EXPECT_EQ(groups(), no_editor);
    // What was discarded or saved is read from disk when the folder comes back.
    ASSERT_TRUE(window_->open_folder(scratch_ / "first"));
    EXPECT_EQ(current_text(), "xalpha");
    EXPECT_FALSE(window_->current_document()->is_dirty());
}

TEST_F(RestoreEditorsTest, TheEditorsAreSavedAsTheyChange) {
    workspace_ = folder("first");
    create_window();
    open(file("first/a.txt"));
    ASSERT_TRUE(wait_until([&] { return saved_editors_name("a.txt"); }));
    // Once the window has settled, a tab is the one change left that asks for a write.
    QTest::qWait(static_cast<int>(2 * ui::WindowStateKeeper::write_delay.count()));
    open(file("first/b.txt"));
    EXPECT_TRUE(wait_until([&] { return saved_editors_name("b.txt"); }));
}

TEST_F(RestoreEditorsTest, TheWindowClosedLastIsTheOneWhoseEditorsAreKept) {
    leave({file("first/a.txt")});
    workspace_ = folder("first");
    create_window();
    open(file("first/b.txt"));
    // The window has written what it will have at its close.
    ASSERT_TRUE(wait_until([&] { return saved_editors_name("b.txt"); }));
    QTest::qWait(static_cast<int>(2 * ui::WindowStateKeeper::write_delay.count()));
    // Another window of the folder saves other editors while this one is open.
    workbench::StateStore other(state_directory_, folder("first").id, logger_);
    other.set(workbench::StateScope::workspace, "editor.layout", nlohmann::json{{"version", 99}});
    ASSERT_TRUE(other.flush().has_value());
    close_window();
    EXPECT_EQ(restarted(), (Groups{{"a.txt", "b.txt*"}}));
}

TEST_F(RestoreEditorsTest, AGroupThatARestoreReplacesIsDeleted) {
    leave({file("first/a.txt")});
    workspace_ = folder("first");
    create_window();
    EXPECT_EQ(group_widgets(), 1u);
    // Each time the one group that is the whole area is replaced.
    ASSERT_TRUE(window_->open_folder(scratch_ / "second"));
    EXPECT_EQ(group_widgets(), 1u);
    ASSERT_TRUE(window_->open_folder(scratch_ / "first"));
    EXPECT_EQ(group_widgets(), 1u);
}

TEST_F(RestoreEditorsTest, ExtensionsAreToldOfTheRestoredFiles) {
    extension_dirs_ = {ANVIL_WORKSPACE_EXTENSION};
    leave({file("first/a.txt", "restored text")});
    workspace_ = folder("first");
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(wait_host_ready());
    const json seen = run("anvil.workspace.report", json::array({"/x"}));
    ASSERT_EQ(seen["documents"].size(), 1u) << seen["documents"].dump();
    EXPECT_EQ(seen["documents"][0]["text"], "restored text");
    EXPECT_EQ(seen["activeEditor"], window_->current_uri().to_string());
}

TEST_F(RestoreEditorsTest, AStartThatReopensTheLastFolderHasItsEditors) {
    leave({file("first/a.txt")});
    workspace_.reset();
    reopen_folder_ = true;
    create_window();
    ASSERT_TRUE(window_->workspace().has_value());
    EXPECT_EQ(groups(), (Groups{{"a.txt*"}}));
}

namespace {

class UntitledTitleTest : public MainWindowTest {
protected:
    void SetUp() override {
        MainWindowTest::SetUp();
        settings_file_ = write("settings.json", "{}");
    }
    // The title and the description of a tab of the focused group, as "title|description".
    std::string tab(int index) {
        const ui::TabStrip::Tab info = window_->tab_strip()->tab(index);
        return (info.title + "|" + info.description).toStdString();
    }
    std::string current_tab() {
        return tab(window_->tab_strip()->current_index());
    }
    void double_click_strip(ui::TabStrip* strip) {
        const QPoint empty(strip->tab_rect(strip->count() - 1).right() + 40, 10);
        ASSERT_TRUE(strip->rect().contains(empty));
        QTest::mouseDClick(strip, Qt::LeftButton, Qt::NoModifier, empty);
        QApplication::processEvents();
    }
};

} // namespace

TEST_F(UntitledTitleTest, TheTabAndTheWindowFollowTheFirstLine) {
    create_window();
    EXPECT_EQ(current_tab(), "Untitled-1|");
    type("  Shopping");
    EXPECT_EQ(current_tab(), "Shopping|Untitled-1");
    EXPECT_EQ(window_->windowTitle(), "Shopping — Anvil[*]");
    type("   list");
    EXPECT_EQ(current_tab(), "Shopping list|Untitled-1");
    QTest::keyClick(window_->view(), Qt::Key_Return);
    type("milk");
    EXPECT_EQ(current_tab(), "Shopping list|Untitled-1");
    window_->resize(900, 360);
    window_->show();
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        QTest::qWait(100);
        window_->grab().save(QString::fromUtf8(directory) + "/untitled_title.png");
    }
    // Undone to nothing, the document has its own name again.
    while (window_->current_document()->text().size() > 0) {
        window_->commands().execute("undo");
    }
    EXPECT_EQ(current_tab(), "Untitled-1|");
    EXPECT_EQ(window_->windowTitle(), "Untitled-1 — Anvil[*]");
}

TEST_F(UntitledTitleTest, EveryGroupThatShowsTheDocumentHasItsTitle) {
    create_window();
    window_->resize(900, 600);
    window_->show();
    QApplication::processEvents();
    const core::Uri uri = window_->current_uri();
    window_->commands().execute("workbench.action.splitEditorRight");
    window_->editor_layout().open(window_->editor_layout().focused(), uri);
    type("shared");
    for (auto* group : window_->editor_area()->groups()) {
        EXPECT_EQ(group->tabs()->tab(0).title, "shared") << static_cast<unsigned>(group->id());
    }
}

TEST_F(UntitledTitleTest, TheSettingNameKeepsTheNameAlsoWhenItChanges) {
    create_window();
    type("notes");
    ASSERT_EQ(current_tab(), "notes|Untitled-1");
    write("settings.json", R"j({"workbench.editor.untitled.labelFormat": "name"})j");
    EXPECT_TRUE(wait_until([&] { return current_tab() == "Untitled-1|"; }));
    EXPECT_EQ(window_->windowTitle(), "Untitled-1 — Anvil[*]");
    type("s");
    EXPECT_EQ(current_tab(), "Untitled-1|");
    write("settings.json", "{}");
    EXPECT_TRUE(wait_until([&] { return current_tab() == "notess|Untitled-1"; }));
}

TEST_F(UntitledTitleTest, TheQuestionAboutUnsavedChangesAndGoToFileUseTheTitle) {
    create_window(false, true);
    type("draft");
    ASSERT_TRUE(window_->commands().execute("workbench.action.quickOpen"));
    std::vector<std::pair<QString, QString>> offered;
    for (const std::size_t item : window_->command_palette()->shown_items()) {
        const ui::QuickPickItem& row = window_->command_palette()->items()[item];
        offered.emplace_back(row.label, row.description);
    }
    EXPECT_EQ(offered, (std::vector<std::pair<QString, QString>>{{"draft", "Untitled-1"}}));
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Escape);

    QString question;
    answer_next_prompt(QMessageBox::Cancel, [&] {
        question = qobject_cast<QMessageBox*>(QApplication::activeModalWidget())->text();
    });
    EXPECT_FALSE(window_->close_document(0));
    EXPECT_EQ(question, "Save changes to draft?");
}

TEST_F(UntitledTitleTest, ADocumentThatStartsWithTextAndOneThatIsReopenedHaveTitles) {
    create_window();
    ASSERT_TRUE(window_->commands().execute("workbench.action.keybindingsReference"));
    EXPECT_FALSE(window_->tab_strip()->tab(1).description.isEmpty()) << current_tab();
    type("A heading\n");
    window_->view()->select_range({0, 0});
    type("My ");
    const std::string titled = current_tab();
    ASSERT_EQ(titled.substr(0, 3), "My ") << titled;
    answer_next_prompt(QMessageBox::Discard);
    ASSERT_TRUE(window_->close_document(1));
    ASSERT_TRUE(window_->commands().execute("workbench.action.reopenClosedEditor"));
    EXPECT_EQ(current_tab().substr(0, current_tab().find('|')), titled.substr(0, titled.find('|')));
}

TEST_F(UntitledTitleTest, ADoubleClickOnTheEmptyStripOpensAnUntitledDocumentAsTheLastTab) {
    create_window();
    // Wide enough that the strips of two groups have room beside their tabs.
    window_->resize(1800, 600);
    window_->show();
    window_->activateWindow();
    QApplication::processEvents();
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "a").string())));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "b").string())));
    // The tab in the middle is the active one.
    window_->tab_strip()->set_current_index(1);
    window_->editor_layout().activate(window_->editor_layout().focused(), 1);
    double_click_strip(window_->tab_strip());
    ASSERT_EQ(window_->tab_strip()->count(), 4);
    EXPECT_EQ(window_->tab_strip()->current_index(), 3);
    EXPECT_EQ(window_->tab_strip()->tab(3).title, "Untitled-2");
    EXPECT_EQ(QApplication::focusWidget(), window_->view());

    // In the group whose strip it was, which then has the focus.
    const auto first = window_->editor_layout().focused();
    window_->commands().execute("workbench.action.splitEditorRight");
    ASSERT_NE(window_->editor_layout().focused(), first);
    double_click_strip(window_->editor_area()->group(first)->tabs());
    EXPECT_EQ(window_->editor_layout().focused(), first);
    EXPECT_EQ(window_->editor_area()->group(first)->tabs()->count(), 5);
}

namespace {

class FilesOnDiskTest : public MainWindowTest {
protected:
    void SetUp() override {
        MainWindowTest::SetUp();
        settings_file_ = write("settings.json", "{}");
    }

    std::filesystem::path open(const std::string& name, std::string_view bytes) {
        const auto path = write(name, bytes);
        EXPECT_TRUE(window_->open_file(QString::fromStdString(path.string())));
        return path;
    }
    // As a program does that writes the file it finds, where `write` renames another over it.
    static void write_in_place(const std::filesystem::path& path, std::string_view bytes) {
        std::ofstream file(path, std::ios::binary | std::ios::trunc);
        file << bytes;
    }
    static std::string on_disk(const std::filesystem::path& path) {
        return platform::read_file(path).value_or("<unreadable>");
    }
    bool shows(const std::string& text) {
        return wait_until([&] { return current_text() == text; });
    }
    // Longer than the window waits after the first event of a file.
    static void settle() {
        QTest::qWait(300);
    }
    ui::TabStrip::Tab current_tab() const {
        return window_->tab_strip()->tab(window_->tab_strip()->current_index());
    }
    bool dirty() const {
        return window_->current_document()->is_dirty();
    }

    // Clicks the button with this title in each question about a changed file, and counts them.
    void answer_conflicts(const QString& title) {
        auto* timer = new QTimer(window_.get());
        timer->setInterval(5);
        QObject::connect(timer, &QTimer::timeout, timer, [this, title] {
            auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
            if (!box || !box->isVisible()) {
                return;
            }
            questions_.push_back(box->text());
            for (QAbstractButton* button : box->buttons()) {
                if (button->text().remove('&') == title) {
                    button->click();
                    return;
                }
            }
            ADD_FAILURE() << "no button " << title.toStdString();
            box->reject();
        });
        timer->start();
    }

    std::vector<QString> questions_;
};

TEST_F(FilesOnDiskTest, ADocumentWithoutUnsavedChangesTakesWhatAnotherProgramWrites) {
    create_window();
    const auto path = open("a.txt", "first");
    write_in_place(path, "written in place");
    EXPECT_TRUE(shows("written in place"));
    EXPECT_FALSE(dirty());
    EXPECT_FALSE(window_->isWindowModified());
    EXPECT_FALSE(current_tab().dirty);

    ASSERT_TRUE(platform::write_file(path, "renamed over it").has_value());
    EXPECT_TRUE(shows("renamed over it"));
    // The file that is watched now is the one that was renamed there.
    write_in_place(path, "and written in place again");
    EXPECT_TRUE(shows("and written in place again"));
    ASSERT_TRUE(platform::write_file(path, "renamed over it again").has_value());
    EXPECT_TRUE(shows("renamed over it again"));
}

TEST_F(FilesOnDiskTest, TheFileOfEveryOpenTabIsFollowed) {
    create_window();
    const auto first = open("a.txt", "a");
    std::filesystem::create_directories(scratch_ / "below");
    const auto second = open("below/b.txt", "b");
    write_in_place(first, "a changed");
    write_in_place(second, "b changed");
    EXPECT_TRUE(shows("b changed"));
    ASSERT_TRUE(window_->open_file(QString::fromStdString(first.string())));
    EXPECT_EQ(current_text(), "a changed");
}

TEST_F(FilesOnDiskTest, TheCaretAndTheScrollPositionStayAtTheirLineAndColumn) {
    create_window();
    window_->resize(800, 500);
    std::string before;
    std::string after;
    for (int line = 1; line <= 200; ++line) {
        before += "line " + std::to_string(line) + "\n";
        after += "LINE number " + std::to_string(line) + "\n";
    }
    const auto path = open("a.txt", before);
    const core::Text& text = window_->current_document()->text();
    const std::size_t caret = text.offset_at({.line = 120, .column = 3});
    window_->view()->select_range({caret, caret});
    QApplication::processEvents();
    const int scrolled = window_->view()->verticalScrollBar()->value();
    ASSERT_GT(scrolled, 0);
    ASSERT_EQ(label_text("Ln "), "Ln 121, Col 4");

    write_in_place(path, after);
    ASSERT_TRUE(shows(after));
    EXPECT_EQ(label_text("Ln "), "Ln 121, Col 4");
    EXPECT_EQ(window_->view()->verticalScrollBar()->value(), scrolled);
}

TEST_F(FilesOnDiskTest, UndoTakesBackWhatWasReloadedInOneStep) {
    create_window();
    const auto path = open("a.txt", "old");
    type("X");
    ASSERT_TRUE(window_->save());
    write_in_place(path, "from outside");
    ASSERT_TRUE(shows("from outside"));
    window_->view()->undo();
    EXPECT_EQ(current_text(), "Xold");
    EXPECT_TRUE(dirty());
}

TEST_F(FilesOnDiskTest, ADocumentWithUnsavedChangesKeepsItsText) {
    create_window();
    const auto path = open("a.txt", "old");
    type("X");
    write_in_place(path, "from outside");
    settle();
    EXPECT_EQ(current_text(), "Xold");
    EXPECT_TRUE(dirty());
}

TEST_F(FilesOnDiskTest, TheLineEndingOfTheFileIsTakenWithItsContent) {
    create_window();
    const auto path = open("a.txt", "a\nb");
    write_in_place(path, "a\r\nb");
    settle();
    EXPECT_EQ(window_->current_document()->line_ending(), core::LineEnding::crlf);
    EXPECT_FALSE(dirty());
    type("X");
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(on_disk(path), "Xa\r\nb");
}

TEST_F(FilesOnDiskTest, SavingAsksBeforeItWritesOverAChangedFileAndCancelKeepsBoth) {
    create_window();
    const auto path = open("a.txt", "old");
    type("X");
    write_in_place(path, "from outside");
    // At once, before any event of the file has been looked at.
    answer_conflicts("Cancel");
    EXPECT_FALSE(window_->save());
    ASSERT_EQ(questions_.size(), 1u);
    EXPECT_EQ(questions_[0], "Failed to save 'a.txt': the content of the file is newer.");
    EXPECT_EQ(on_disk(path), "from outside");
    EXPECT_EQ(current_text(), "Xold");
    EXPECT_TRUE(dirty());
}

TEST_F(FilesOnDiskTest, OverwriteWritesTheDocumentAndTheNextSaveDoesNotAsk) {
    create_window();
    const auto path = open("a.txt", "old");
    type("X");
    write_in_place(path, "from outside");
    answer_conflicts("Overwrite");
    EXPECT_TRUE(window_->save());
    EXPECT_EQ(on_disk(path), "Xold");
    EXPECT_FALSE(dirty());
    type("Y");
    EXPECT_TRUE(window_->save());
    EXPECT_EQ(on_disk(path), "XYold");
    EXPECT_EQ(questions_.size(), 1u);
}

TEST_F(FilesOnDiskTest, RevertInTheQuestionTakesTheFile) {
    create_window();
    const auto path = open("a.txt", "old");
    type("X");
    write_in_place(path, "from outside");
    answer_conflicts("Revert");
    EXPECT_TRUE(window_->save());
    EXPECT_EQ(current_text(), "from outside");
    EXPECT_EQ(on_disk(path), "from outside");
    EXPECT_FALSE(dirty());
}

TEST_F(FilesOnDiskTest, SavingADocumentWithoutUnsavedChangesTakesTheFileInsteadOfWritingOverIt) {
    create_window();
    const auto path = open("a.txt", "old");
    write_in_place(path, "from outside");
    answer_conflicts("Cancel");
    EXPECT_TRUE(window_->save());
    EXPECT_EQ(on_disk(path), "from outside");
    EXPECT_EQ(current_text(), "from outside");
    EXPECT_TRUE(questions_.empty());
}

TEST_F(FilesOnDiskTest, TheEditorsOwnSavesAreNoChange) {
    create_window();
    const auto path = open("a.txt", "a\r\nb\nc\r\n");
    answer_conflicts("Cancel");
    for (const char* typed : {"1", "2", "3"}) {
        type(typed);
        ASSERT_TRUE(window_->save());
        settle();
        EXPECT_FALSE(dirty());
        type("x");
        ASSERT_TRUE(window_->save());
    }
    EXPECT_TRUE(questions_.empty());
    EXPECT_EQ(on_disk(path), window_->current_document()->to_file_bytes());
}

TEST_F(FilesOnDiskTest, SaveAllAsksForTheChangedFileAndCancelStopsTheRest) {
    create_window();
    const auto first = open("a.txt", "a");
    type("1");
    const auto second = open("b.txt", "b");
    type("2");
    write_in_place(first, "outside");
    answer_conflicts("Cancel");
    EXPECT_FALSE(window_->save_all());
    EXPECT_EQ(questions_.size(), 1u);
    EXPECT_EQ(on_disk(first), "outside");
    EXPECT_EQ(on_disk(second), "b");
}

TEST_F(FilesOnDiskTest, SaveAsAsksForTheDocumentsOwnFileAndNotForAnotherThatItReplaces) {
    create_window();
    const auto path = open("a.txt", "old");
    const auto other = write("other.txt", "replaced on purpose");
    type("X");
    write_in_place(path, "from outside");
    answer_conflicts("Cancel");
    EXPECT_FALSE(window_->save_as(QString::fromStdString(path.string())));
    EXPECT_EQ(questions_.size(), 1u);
    EXPECT_EQ(on_disk(path), "from outside");

    EXPECT_TRUE(window_->save_as(QString::fromStdString(other.string())));
    EXPECT_EQ(on_disk(other), "Xold");
    EXPECT_EQ(questions_.size(), 1u);
    // The document is followed under its new name.
    write_in_place(other, "changed under the new name");
    EXPECT_TRUE(shows("changed under the new name"));
}

TEST_F(FilesOnDiskTest, ClosingAndSavingKeepsTheTabWhenTheQuestionIsCancelled) {
    create_window(false, true);
    const auto path = open("a.txt", "old");
    type("X");
    write_in_place(path, "from outside");
    std::vector<QString> texts;
    auto* timer = new QTimer(window_.get());
    timer->setInterval(5);
    QObject::connect(timer, &QTimer::timeout, timer, [&] {
        auto* box = qobject_cast<QMessageBox*>(QApplication::activeModalWidget());
        if (!box || !box->isVisible()) {
            return;
        }
        texts.push_back(box->text());
        box->button(texts.size() == 1 ? QMessageBox::Save : QMessageBox::Cancel)->click();
    });
    timer->start();
    const std::size_t open_before = window_->open_document_count();
    EXPECT_FALSE(
        window_->close_document(static_cast<std::size_t>(window_->tab_strip()->current_index())));
    timer->stop();
    ASSERT_EQ(texts.size(), 2u);
    EXPECT_TRUE(texts[1].contains("the content of the file is newer"));
    EXPECT_EQ(window_->open_document_count(), open_before);
    EXPECT_EQ(on_disk(path), "from outside");
    EXPECT_TRUE(dirty());
}

TEST_F(FilesOnDiskTest, AutoSaveAfterADelayNeverWritesOverAChangedFile) {
    settings_file_ =
        write("settings.json", R"j({"files.autoSave": "afterDelay", "files.autoSaveDelay": 400})j");
    create_window();
    const auto path = open("a.txt", "old");
    answer_conflicts("Overwrite");
    type("X");
    write_in_place(path, "from outside");
    ASSERT_TRUE(
        wait_until([&] { return window_->status_bar().message().startsWith("Auto save failed"); }));
    EXPECT_EQ(window_->status_bar().message(), "Auto save failed: a.txt has changed on disk");
    EXPECT_EQ(on_disk(path), "from outside");
    EXPECT_TRUE(dirty());
    EXPECT_TRUE(questions_.empty());
}

TEST_F(FilesOnDiskTest, SavingCanBeSetToOverwriteWithoutAsking) {
    settings_file_ =
        write("settings.json", R"j({"files.saveConflictResolution": "overwriteFileOnDisk"})j");
    create_window();
    const auto path = open("a.txt", "old");
    answer_conflicts("Cancel");
    type("X");
    write_in_place(path, "from outside");
    EXPECT_TRUE(window_->save());
    EXPECT_EQ(on_disk(path), "Xold");
    EXPECT_TRUE(questions_.empty());
}

TEST_F(FilesOnDiskTest, TheTabOfADeletedFileIsMarkedUntilTheFileIsThereAgain) {
    create_window();
    const auto path = open("a.txt", "kept");
    EXPECT_FALSE(current_tab().deleted);
    std::filesystem::remove(path);
    ASSERT_TRUE(wait_until([&] { return current_tab().deleted; }));
    EXPECT_TRUE(current_tab().tooltip.endsWith(" • Deleted"));
    EXPECT_EQ(current_text(), "kept");
    EXPECT_FALSE(dirty());
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        QApplication::processEvents();
        window_->grab().toImage().save(QString::fromUtf8(directory) + "/deleted_tab.png");
    }

    ASSERT_TRUE(platform::write_file(path, "back").has_value());
    ASSERT_TRUE(shows("back"));
    EXPECT_FALSE(current_tab().deleted);
    EXPECT_FALSE(current_tab().tooltip.contains("Deleted"));
}

TEST_F(FilesOnDiskTest, SavingWritesADeletedFileAgainAndTakesTheMarkOff) {
    create_window();
    const auto path = open("a.txt", "kept");
    answer_conflicts("Cancel");
    type("X");
    std::filesystem::remove(path);
    ASSERT_TRUE(wait_until([&] { return current_tab().deleted; }));
    ASSERT_TRUE(window_->save());
    EXPECT_FALSE(current_tab().deleted);
    EXPECT_EQ(on_disk(path), "Xkept");
    EXPECT_TRUE(questions_.empty());
}

TEST_F(FilesOnDiskTest, AFileIsFollowedWhenItsDirectoryGoesAndComesBack) {
    create_window();
    const auto directory = scratch_ / "deep" / "er";
    std::filesystem::create_directories(directory);
    const auto path = open("deep/er/a.txt", "first");
    std::filesystem::remove_all(scratch_ / "deep");
    ASSERT_TRUE(wait_until([&] { return current_tab().deleted; }));
    std::filesystem::create_directories(scratch_ / "deep");
    settle();
    std::filesystem::create_directories(directory);
    settle();
    ASSERT_TRUE(platform::write_file(path, "again").has_value());
    EXPECT_TRUE(shows("again"));
    EXPECT_FALSE(current_tab().deleted);
}

TEST_F(FilesOnDiskTest, ARenamedDocumentIsFollowedUnderItsNewName) {
    create_window();
    const auto path = open("a.txt", "first");
    std::filesystem::remove(path);
    ASSERT_TRUE(wait_until([&] { return current_tab().deleted; }));
    const auto renamed = scratch_ / "b.txt";
    ASSERT_TRUE(window_->save_as(QString::fromStdString(renamed.string())));
    EXPECT_FALSE(current_tab().deleted);
    ASSERT_TRUE(platform::write_file(path, "the old name").has_value());
    settle();
    EXPECT_EQ(current_text(), "first");
    write_in_place(renamed, "second");
    EXPECT_TRUE(shows("second"));
}

TEST_F(FilesOnDiskTest, AutoSaveOnFocusChangeNeverWritesOverAChangedFile) {
    settings_file_ = write("settings.json", R"j({"files.autoSave": "onFocusChange"})j");
    create_window();
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    const auto path = open("a.txt", "old");
    window_->view()->setFocus();
    answer_conflicts("Overwrite");
    type("X");
    write_in_place(path, "from outside");
    auto* elsewhere = new QLineEdit(window_.get());
    elsewhere->show();
    elsewhere->setFocus();
    QApplication::processEvents();
    EXPECT_EQ(window_->status_bar().message(), "Auto save failed: a.txt has changed on disk");
    EXPECT_EQ(on_disk(path), "from outside");
    EXPECT_TRUE(questions_.empty());
}

TEST_F(FilesOnDiskTest, RestoredAndReopenedEditorsAreFollowed) {
    state_directory_ = scratch_ / "state";
    create_window();
    const auto path = open("a.txt", "first");
    window_->close();
    window_.reset();

    create_window();
    ASSERT_EQ(current_text(), "first");
    write_in_place(path, "restored and changed");
    ASSERT_TRUE(shows("restored and changed"));

    ASSERT_TRUE(
        window_->close_document(static_cast<std::size_t>(window_->tab_strip()->current_index())));
    window_->commands().execute("workbench.action.reopenClosedEditor");
    ASSERT_EQ(current_text(), "restored and changed");
    write_in_place(path, "reopened and changed");
    EXPECT_TRUE(shows("reopened and changed"));
}

TEST_F(FilesOnDiskTest, ClosingTheTabOfADeletedFileForgetsThatItWasGone) {
    create_window();
    const auto path = open("a.txt", "first");
    std::filesystem::remove(path);
    ASSERT_TRUE(wait_until([&] { return current_tab().deleted; }));
    ASSERT_TRUE(
        window_->close_document(static_cast<std::size_t>(window_->tab_strip()->current_index())));
    open("a.txt", "made again");
    EXPECT_FALSE(current_tab().deleted);
}

TEST_F(FilesOnDiskTest, ExtensionsLearnOfAChangeOfTheLineEndingAlone) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto path = open("a.txt", "one\ntwo");
    ASSERT_TRUE(wait_until([&] { return run("anvil.docs.active")["eol"] == "lf"; }));
    run("anvil.docs.saves");
    write_in_place(path, "one\r\ntwo");
    EXPECT_TRUE(wait_until([&] { return run("anvil.docs.active")["eol"] == "crlf"; }));
    EXPECT_EQ(run("anvil.docs.active")["isDirty"], false);
}

TEST_F(FilesOnDiskTest, ExtensionsLearnThatARevertToTheSameTextLeavesTheDocumentClean) {
    create_window(true);
    if (!window_) {
        return;
    }
    open("a.txt", "same");
    ASSERT_TRUE(wait_until([&] { return run("anvil.docs.active")["text"] == "same"; }));
    type("X");
    QKeyEvent backspace(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
    QApplication::sendEvent(window_->view(), &backspace);
    ASSERT_EQ(current_text(), "same");
    ASSERT_TRUE(wait_until([&] { return run("anvil.docs.active")["isDirty"] == true; }));
    ASSERT_TRUE(window_->revert());
    EXPECT_TRUE(wait_until([&] { return run("anvil.docs.active")["isDirty"] == false; }));
}

TEST_F(FilesOnDiskTest, ExtensionsSeeTheReloadAsAChangeOfACleanDocument) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto path = open("a.txt", "one\ntwo");
    ASSERT_TRUE(wait_until([&] { return run("anvil.docs.active")["text"] == "one\ntwo"; }));
    run("anvil.docs.changes");
    run("anvil.docs.saves");

    write_in_place(path, "one\r\nTWO");
    ASSERT_TRUE(wait_until([&] { return run("anvil.docs.active")["text"] == "one\r\nTWO"; }));
    const json active = run("anvil.docs.active");
    EXPECT_EQ(active["isDirty"], false);
    EXPECT_EQ(active["eol"], "crlf");
    const json changes = run("anvil.docs.changes");
    ASSERT_EQ(changes.size(), 1u) << changes.dump();
    EXPECT_EQ(changes[0]["isDirty"], false);
    EXPECT_EQ(changes[0]["contentChanges"][0]["text"], "one\r\nTWO");
    EXPECT_EQ(run("anvil.docs.saves"), json::array());
}

TEST_F(FilesOnDiskTest, ExtensionsSeeWhatASaveChangesAndTheirSavesDoTheSame) {
    settings_file_ = write("settings.json", R"j({"files.trimTrailingWhitespace": true})j");
    create_window(true);
    if (!window_) {
        return;
    }
    const auto path = open("a.txt", "one");
    ASSERT_TRUE(wait_until([&] { return run("anvil.docs.active")["text"] == "one"; }));
    type("x  ");
    run("anvil.docs.changes");
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(on_disk(path), "x  one");
    window_->view()->select_range(core::Selection::caret(6));
    type("  ");
    ASSERT_TRUE(window_->save());
    EXPECT_EQ(on_disk(path), "x  one");
    // The caret that was after the blanks is at the end of the line for the extension too.
    ASSERT_TRUE(wait_until([&] {
        return run("anvil.docs.active")["selections"] == json::parse("[[0, 6, 0, 6]]");
    })) << run("anvil.docs.active")["selections"].dump();
    // The extension saw the blanks typed and then taken away by the save.
    json changes;
    ASSERT_TRUE(wait_until([&] {
        for (const json& change : run("anvil.docs.changes")) {
            changes.push_back(change);
        }
        return std::ranges::any_of(changes, [](const json& change) {
            const json& edits = change["contentChanges"];
            return !edits.empty() && edits[0]["text"] == "";
        });
    })) << changes.dump();
    window_->view()->select_range(core::Selection::caret(6));
    type("   ");
    ASSERT_TRUE(wait_until([&] { return run("anvil.docs.active")["text"] == "x  one   "; }));
    EXPECT_EQ(run("anvil.docs.save"), true);
    EXPECT_EQ(on_disk(path), "x  one");
    EXPECT_EQ(current_text(), "x  one");
    EXPECT_FALSE(dirty());
}

TEST_F(FilesOnDiskTest, AnExtensionCannotSaveOverAChangedFileUnlessTheSettingSaysSo) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto path = open("a.txt", "old");
    ASSERT_TRUE(wait_until([&] { return run("anvil.docs.active")["text"] == "old"; }));
    type("X");
    write_in_place(path, "from outside");
    EXPECT_EQ(run("anvil.docs.save"), false);
    EXPECT_EQ(on_disk(path), "from outside");

    write("settings.json", R"j({"files.saveConflictResolution": "overwriteFileOnDisk"})j");
    ASSERT_TRUE(wait_until([&] { return run("anvil.docs.save") == true; }));
    EXPECT_EQ(on_disk(path), "Xold");
}

TEST_F(FilesOnDiskTest, ADocumentThatAnExtensionOpenedIsCurrentWhenTheWindowShowsIt) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto path = write("later.txt", "first");
    ASSERT_EQ(run("anvil.docs.open", json::array({path.string()}))["text"], "first");
    write_in_place(path, "changed while only the extension had it");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    EXPECT_EQ(current_text(), "changed while only the extension had it");
    EXPECT_FALSE(dirty());
    ASSERT_TRUE(wait_until([&] {
        return run("anvil.docs.active")["text"] == "changed while only the extension had it";
    }));
}

} // namespace

namespace {

// The keys as a window gets them, with the bindings in front of the view and the side bar able to
// take the focus.
class EditKeysTest : public MainWindowTest {
protected:
    void open_text(std::string_view text) {
        create_window();
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", text).string())));
        window_->commands().execute("workbench.view.explorer");
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        QApplication::processEvents();
    }
    void press(Qt::Key key, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QTest::keyClick(window_->view(), key, modifiers);
        QApplication::processEvents();
        EXPECT_EQ(QApplication::focusWidget(), window_->view());
    }
};

TEST_F(EditKeysTest, TabAndShiftTabIndentAndOutdentTheSelectedLines) {
    open_text("one\ntwo\nthree");
    press(Qt::Key_A, Qt::ControlModifier);
    press(Qt::Key_Tab);
    EXPECT_EQ(current_text(), "    one\n    two\n    three");
    press(Qt::Key_Tab);
    EXPECT_EQ(current_text(), "        one\n        two\n        three");
    press(Qt::Key_Backtab, Qt::ShiftModifier);
    EXPECT_EQ(current_text(), "    one\n    two\n    three");
    // The lines stay selected.
    press(Qt::Key_BracketLeft, Qt::ControlModifier);
    EXPECT_EQ(current_text(), "one\ntwo\nthree");
    press(Qt::Key_BracketRight, Qt::ControlModifier);
    EXPECT_EQ(current_text(), "    one\n    two\n    three");
    window_->view()->undo();
    EXPECT_EQ(current_text(), "one\ntwo\nthree");
}

TEST_F(EditKeysTest, TabFollowsTheSettingsOfIndentation) {
    settings_file_ =
        write("settings.json", R"j({"editor.insertSpaces": false, "editor.tabSize": 2})j");
    open_text("one\ntwo");
    press(Qt::Key_A, Qt::ControlModifier);
    press(Qt::Key_Tab);
    EXPECT_EQ(current_text(), "\tone\n\ttwo");
}

TEST_F(EditKeysTest, CtrlBackspaceAndCtrlDeleteDeleteByWord) {
    open_text("hello world again");
    press(Qt::Key_End);
    press(Qt::Key_Backspace, Qt::ControlModifier);
    EXPECT_EQ(current_text(), "hello world ");
    press(Qt::Key_Home);
    press(Qt::Key_Delete, Qt::ControlModifier);
    EXPECT_EQ(current_text(), " world ");
    window_->view()->undo();
    EXPECT_EQ(current_text(), "hello world ");
}

} // namespace

namespace {

class IndentationTest : public MainWindowTest {
protected:
    void SetUp() override {
        MainWindowTest::SetUp();
        settings_file_ = write("settings.json", "{}");
    }

    void open(const std::string& name, std::string_view bytes) {
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write(name, bytes).string())));
        window_->resize(900, 600);
        QApplication::processEvents();
    }
    std::string text() const {
        return window_->current_document()->text().to_string();
    }
    // What a Tab at the end of the document adds.
    std::string tab_adds() {
        const std::size_t end = window_->current_document()->text().size();
        window_->view()->select_range(core::Selection::caret(end));
        const std::string before = text();
        window_->commands().execute("tab");
        const std::string added = text().substr(before.size());
        window_->commands().execute("undo");
        return added;
    }

    // Indented by two spaces, and ending in a word.
    static constexpr const char* two = "a\n  b\n  c\nword";
};

TEST_F(IndentationTest, AFileIsIndentedAsItsContentShows) {
    create_window();
    open("two.txt", two);
    EXPECT_EQ(window_->view()->indentation(), (core::Indentation{2, true}));
    EXPECT_EQ(tab_adds(), "  ") << "to the next multiple of two";
    open("tabs.txt", "a\n\tb\n\tc\n");
    EXPECT_EQ(tab_adds(), "\t");
    open("plain.txt", "");
    EXPECT_EQ(tab_adds(), "    ");
    // Each keeps its own.
    open("two.txt", two);
    EXPECT_EQ(window_->view()->indentation(), (core::Indentation{2, true}));
}

TEST_F(IndentationTest, TheSettingsDecideWhatTheContentDoesNotAndAllOfItWithoutDetection) {
    settings_file_ = write("settings.json", R"j({"editor.tabSize": 8})j");
    create_window();
    open("plain.txt", "word");
    EXPECT_EQ(window_->view()->indentation(), (core::Indentation{8, true}));
    open("two.txt", two);
    EXPECT_EQ(window_->view()->indentation(), (core::Indentation{2, true}));

    window_->change_setting("editor.detectIndentation", false);
    EXPECT_EQ(window_->view()->indentation(), (core::Indentation{8, true}));
    EXPECT_EQ(tab_adds(), "    ") << "from column 4 to column 8";
    window_->change_setting("editor.detectIndentation", true);
    EXPECT_EQ(window_->view()->indentation(), (core::Indentation{2, true}));

    open("plain.txt", "word");
    window_->change_setting("editor.tabSize", 3);
    EXPECT_EQ(window_->view()->indentation(), (core::Indentation{3, true}));
}

TEST_F(IndentationTest, TypingDoesNotChangeTheIndentation) {
    create_window();
    for (const QString& line : {QString("a"), QString("  b"), QString("  c")}) {
        type(line);
        QKeyEvent enter(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(window_->view(), &enter);
    }
    EXPECT_EQ(window_->view()->indentation(), (core::Indentation{4, true}));
}

TEST_F(IndentationTest, ACommentAndAGoToLineColumnUseTheDocumentsTabSize) {
    create_window();
    open("a.py", "a\n  b\n  c\n      x");
    window_->view()->select_range(core::Selection::caret(text().size()));
    window_->commands().execute("editor.action.commentLine");
    // The token goes at the indentation rounded down to a tab stop: 6, and not 4.
    EXPECT_EQ(text(), "a\n  b\n  c\n      # x");

    open("wide.txt", "a\n  b\n  c\n\tz");
    window_->commands().execute("workbench.action.gotoLine");
    QTest::keyClicks(window_->command_palette()->filter_field(), "4:");
    EXPECT_EQ(window_->command_palette()->list()->model()->index(0, 0).data().toString(),
              "Press 'Enter' to go to line 4 or enter a column number (from 1 to 4).");
}

TEST_F(IndentationTest, AReopenedUntitledDocumentIsIndentedAsItsTextShows) {
    create_window(true);
    if (!window_) {
        return;
    }
    window_->commands().execute("workbench.action.files.newUntitledFile");
    const auto enter = [&] {
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Return, Qt::NoModifier);
        QApplication::sendEvent(window_->view(), &press);
    };
    type("a");
    enter();
    type("  b");
    enter();
    type("c"); // Enter keeps the indentation of the line above.
    ASSERT_EQ(text(), "a\n  b\n  c");
    ASSERT_EQ(window_->view()->indentation(), (core::Indentation{4, true}));

    window_->commands().execute("workbench.action.closeActiveEditor");
    window_->commands().execute("workbench.action.reopenClosedEditor");
    ASSERT_EQ(text(), "a\n  b\n  c");
    EXPECT_EQ(window_->view()->indentation(), (core::Indentation{2, true}));
    EXPECT_TRUE(wait_until([&] { return run("anvil.docs.active")["options"]["tabSize"] == 2; }));
}

TEST_F(IndentationTest, ExtensionsSeeTheIndentationOfEachEditor) {
    create_window(true);
    if (!window_) {
        return;
    }
    const auto options = [&] { return run("anvil.docs.active")["options"]; };
    open("two.txt", two);
    ASSERT_TRUE(wait_until([&] { return options()["tabSize"] == 2; }));
    EXPECT_EQ(options()["insertSpaces"], true);
    open("tabs.txt", "a\n\tb\n\tc\n");
    ASSERT_TRUE(wait_until([&] { return options()["insertSpaces"] == false; }));
    EXPECT_EQ(options()["tabSize"], 4);

    window_->change_setting("editor.detectIndentation", false);
    EXPECT_TRUE(wait_until([&] { return options()["insertSpaces"] == true; }));
}

} // namespace

namespace {

class WatermarkWindowTest : public MainWindowTest {
protected:
    // A window without an editor that is tall enough for the list.
    void start() {
        untitled_if_empty_ = false;
        create_window();
        window_->resize(1000, 700);
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        QApplication::processEvents();
    }

    // The rows that are on screen, from the top.
    std::vector<QPushButton*> rows() const {
        std::vector<QPushButton*> shown;
        for (const ui::Watermark* list : window_->editor_area()->findChildren<ui::Watermark*>()) {
            for (QPushButton* row : list->findChildren<QPushButton*>()) {
                if (row->isVisible()) {
                    shown.push_back(row);
                }
            }
        }
        std::ranges::sort(shown, {}, [](const QPushButton* row) { return row->y(); });
        return shown;
    }

    std::vector<QString> listed() const {
        std::vector<QString> names;
        for (const QPushButton* row : rows()) {
            names.push_back(row->accessibleName());
        }
        return names;
    }

    QPushButton* row(const QString& title) const {
        for (QPushButton* candidate : rows()) {
            if (candidate->toolTip() == title) {
                return candidate;
            }
        }
        return nullptr;
    }

    const std::vector<QString> without_folder_{"Show All Commands (Ctrl+Shift+P)",
                                               "Open File (Ctrl+O)", "Open Folder (Ctrl+K Ctrl+O)"};
};

} // namespace

TEST_F(WatermarkWindowTest, AWindowWithoutAFolderListsItsCommandsInTheMiddleOfTheEditorArea) {
    start();
    EXPECT_EQ(listed(), without_folder_);
    ui::EditorGroupWidget* group = window_->editor_area()->focused_group();
    const ui::Watermark* list = group->findChild<ui::Watermark*>();
    EXPECT_LE(std::abs(list->geometry().center().x() - group->rect().center().x()), 1);
    EXPECT_LE(std::abs(list->geometry().center().y() - group->rect().center().y()), 1);
    EXPECT_EQ(list->width(), 320);
}

TEST_F(WatermarkWindowTest, AFolderChangesWhichCommandsAreListed) {
    std::filesystem::create_directories(scratch_ / "project");
    start();
    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    QApplication::processEvents();
    EXPECT_EQ(listed(), (std::vector<QString>{"Show All Commands (Ctrl+Shift+P)",
                                              "Go to File (Ctrl+P)", "Open Settings (Ctrl+,)"}));
    window_->close_folder();
    QApplication::processEvents();
    EXPECT_EQ(listed(), without_folder_);
}

TEST_F(WatermarkWindowTest, TheKeysAreThoseOfTheUsersBindingsAndACommandWithoutOneIsLeftOut) {
    // Open Recent is bound too, and is not a command of the editor.
    keybindings_file_ = write("keybindings.json", R"j([
        {"key": "ctrl+alt+o", "command": "workbench.action.files.openFile"},
        {"key": "ctrl+r", "command": "workbench.action.openRecent"}])j");
    start();
    EXPECT_EQ(listed(),
              (std::vector<QString>{"Show All Commands (Ctrl+Shift+P)", "Open File (Ctrl+Alt+O)",
                                    "Open Folder (Ctrl+K Ctrl+O)"}));

    // Another command fills the list up to three.
    write("keybindings.json",
          R"j([{"key": "ctrl+o", "command": "-workbench.action.files.openFile"}])j");
    EXPECT_TRUE(wait_until([&] {
        return listed() == std::vector<QString>{"Show All Commands (Ctrl+Shift+P)",
                                                "Open Folder (Ctrl+K Ctrl+O)",
                                                "Go to File (Ctrl+P)"};
    })) << listed().size();
}

TEST_F(WatermarkWindowTest, AClickOnAnEntryRunsItsCommand) {
    int folder_asked = 0;
    choose_folder_ = [&folder_asked]() -> std::optional<std::filesystem::path> {
        ++folder_asked;
        return std::nullopt;
    };
    start();
    ASSERT_NE(row("Open Folder"), nullptr);
    QTest::mouseClick(row("Open Folder"), Qt::LeftButton);
    EXPECT_TRUE(wait_until([&] { return folder_asked == 1; }));

    QTest::mouseClick(row("Show All Commands"), Qt::LeftButton);
    EXPECT_TRUE(wait_until([&] { return window_->command_palette()->isVisible(); }));
    window_->command_palette()->close();

    bool dialog = false;
    QTimer::singleShot(100, window_.get(), [&dialog] {
        if (auto* open = qobject_cast<QFileDialog*>(QApplication::activeModalWidget())) {
            dialog = true;
            open->reject();
        }
    });
    QTest::mouseClick(row("Open File"), Qt::LeftButton);
    EXPECT_TRUE(wait_until([&] { return dialog; }));
}

TEST_F(WatermarkWindowTest, TabGoesFromTheEmptyGroupToTheEntries) {
    start();
    ASSERT_EQ(QApplication::focusWidget(), window_->editor_area()->focused_group());
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    ASSERT_EQ(QApplication::focusWidget(), rows()[0]);
    QTest::keyClick(QApplication::focusWidget(), Qt::Key_Tab);
    EXPECT_EQ(QApplication::focusWidget(), rows()[1]);
    QTest::keyClick(rows()[0], Qt::Key_Return);
    EXPECT_TRUE(wait_until([&] { return window_->command_palette()->isVisible(); }));
}

TEST_F(WatermarkWindowTest, TheListIsShownOnlyWhileTheAreaIsOneEmptyGroup) {
    start();
    const auto path = write("a.txt", "A");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    QApplication::processEvents();
    EXPECT_TRUE(listed().empty());
    ASSERT_TRUE(window_->close_document(0));
    QApplication::processEvents();
    EXPECT_EQ(listed(), without_folder_);

    // Beside another group, an empty one stays blank, whether or not the other has editors.
    window_->commands().execute("workbench.action.splitEditorRight");
    QApplication::processEvents();
    EXPECT_TRUE(listed().empty());
    ASSERT_TRUE(window_->open_file(QString::fromStdString(path.string())));
    QApplication::processEvents();
    EXPECT_TRUE(listed().empty());
    window_->commands().execute("workbench.action.focusPreviousGroup");
    window_->commands().execute("workbench.action.closeGroup");
    QApplication::processEvents();
    EXPECT_TRUE(listed().empty()) << "the group that is left has the file";
    ASSERT_TRUE(window_->close_document(0));
    QApplication::processEvents();
    EXPECT_EQ(listed(), without_folder_);

    window_->commands().execute("workbench.action.splitEditorRight");
    window_->commands().execute("workbench.action.closeGroup");
    QApplication::processEvents();
    EXPECT_EQ(listed(), without_folder_);
}

TEST_F(WatermarkWindowTest, TheSettingForTipsTurnsTheListOff) {
    settings_file_ = write("settings.json", R"j({"workbench.tips.enabled": false})j");
    start();
    EXPECT_TRUE(listed().empty());
    window_->change_setting("workbench.tips.enabled", true);
    QApplication::processEvents();
    EXPECT_EQ(listed(), without_folder_);
    window_->change_setting("workbench.tips.enabled", false);
    QApplication::processEvents();
    EXPECT_TRUE(listed().empty());
}

TEST_F(WatermarkWindowTest, AShortWindowHasNoListAndTheZoomScalesIt) {
    start();
    window_->resize(1000, 450);
    QApplication::processEvents();
    EXPECT_TRUE(listed().empty());
    window_->resize(1000, 700);
    QApplication::processEvents();
    EXPECT_EQ(listed(), without_folder_);

    window_->resize(1200, 900);
    window_->change_setting("window.zoomLevel", 1);
    QApplication::processEvents();
    ASSERT_EQ(rows().size(), 3U);
    EXPECT_EQ(rows()[0]->height(), window_->zoom().scaled(28));
    EXPECT_EQ(rows()[0]->width(), window_->zoom().scaled(320));
}

TEST_F(WatermarkWindowTest, ADoubleClickBesideTheListStillOpensAnUntitledDocument) {
    start();
    ui::EditorGroupWidget* group = window_->editor_area()->focused_group();
    const QPoint above(group->width() / 2, 20);
    ASSERT_EQ(group->childAt(above), nullptr);
    QTest::mouseDClick(group, Qt::LeftButton, {}, above);
    QApplication::processEvents();
    EXPECT_EQ(window_->open_document_count(), 1u);
}

TEST_F(WatermarkWindowTest, TheListIsDrawnInEveryKindOfTheme) {
    start();
    for (const char* theme :
         {"Dark 2026", "Light 2026", "Default High Contrast", "Default High Contrast Light"}) {
        window_->change_setting("workbench.colorTheme", theme);
        QApplication::processEvents();
        ASSERT_EQ(window_->themes().current(), theme);
        ASSERT_EQ(listed(), without_folder_);
        if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
            window_->grab().save(QString::fromUtf8(directory) + "/watermark " + theme + ".png");
        }
    }
}

namespace {

class UntitledNamesTest : public ChangeLanguageModeTest {
protected:
    std::string name() const {
        return window_->current_uri().path;
    }
    // Closes the tab of the untitled document of that name.
    void close_untitled(const std::string& untitled) {
        const auto& group = *window_->editor_layout().group(window_->editor_layout().focused());
        for (std::size_t i = 0; i < group.tabs.size(); ++i) {
            if (group.tabs[i].path == untitled) {
                ASSERT_TRUE(window_->close_document(i));
                return;
            }
        }
        FAIL() << untitled << " is not open";
    }
};

} // namespace

TEST_F(UntitledNamesTest, ANewDocumentTakesTheLowestNumberThatNoneHas) {
    create_window();
    new_untitled();
    new_untitled();
    EXPECT_EQ(name(), "Untitled-3");
    close_untitled("Untitled-2");
    new_untitled();
    EXPECT_EQ(name(), "Untitled-2");

    close_untitled("Untitled-1");
    close_untitled("Untitled-3");
    new_untitled();
    EXPECT_EQ(name(), "Untitled-1");
    new_untitled();
    EXPECT_EQ(name(), "Untitled-3");

    close_untitled("Untitled-1");
    close_untitled("Untitled-2");
    close_untitled("Untitled-3");
    new_untitled();
    EXPECT_EQ(name(), "Untitled-1");
}

TEST_F(UntitledNamesTest, ADocumentWithAFreedNameStartsAsAnyNewOne) {
    create_window();
    type("# Notes");
    window_->commands().execute(command);
    choose("Python");
    window_->commands().execute("editor.action.toggleWordWrap");
    ASSERT_EQ(shown_language(), "Python");
    ASSERT_EQ(tab_titles(), (std::vector<QString>{"# Notes"}));
    const bool wrapped = window_->view()->wrapping() != ui::EditorView::Wrapping::off;
    ASSERT_TRUE(wrapped);

    ASSERT_TRUE(window_->close_document(0));
    new_untitled();
    ASSERT_EQ(name(), "Untitled-1");
    EXPECT_EQ(shown_language(), "Plain Text");
    EXPECT_EQ(window_->view()->wrapping(), ui::EditorView::Wrapping::off);
    EXPECT_EQ(tab_titles(), (std::vector<QString>{"Untitled-1"}));
    EXPECT_EQ(current_text(), "");
}

TEST_F(UntitledNamesTest, ReopenClosedEditorBringsBackEachClosedDocumentOfAName) {
    create_window();
    type("first");
    ASSERT_TRUE(window_->close_document(0));
    new_untitled();
    ASSERT_EQ(name(), "Untitled-1");
    type("second");
    ASSERT_TRUE(window_->close_document(0));

    window_->commands().execute("workbench.action.reopenClosedEditor");
    EXPECT_EQ(current_text(), "second");
    window_->commands().execute("workbench.action.reopenClosedEditor");
    EXPECT_EQ(current_text(), "first");
    EXPECT_EQ(window_->open_document_count(), 2u);
}

TEST_F(UntitledNamesTest, AFreedNameDoesNotTakeAPlaceOfTheNavigationHistory) {
    untitled_if_empty_ = false;
    create_window();
    ASSERT_TRUE(open(write("a.txt", "A")));
    new_untitled();
    // The file goes first, so that closing the untitled document leaves nothing to show.
    ASSERT_TRUE(window_->close_document(0));
    ASSERT_TRUE(window_->close_document(0));
    new_untitled();
    ASSERT_EQ(name(), "Untitled-1");
    window_->commands().execute("workbench.action.navigateBack");
    EXPECT_EQ(window_->current_uri().file_path(), scratch_ / "a.txt");
}

TEST_F(UntitledNamesTest, TheWindowAndExtensionsShareTheNumbers) {
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_EQ(name(), "Untitled-1");
    const json created = run("anvil.docs.create", json::array({"plaintext", "from an extension"}));
    EXPECT_EQ(created["uri"], "untitled:Untitled-2");
    ASSERT_TRUE(wait_until([&] { return name() == "Untitled-2"; }));
    new_untitled();
    EXPECT_EQ(name(), "Untitled-3");
    EXPECT_EQ(run("anvil.docs.active")["uri"], "untitled:Untitled-3");

    close_untitled("Untitled-1");
    EXPECT_EQ(run("anvil.docs.create", json::array({"plaintext", "again"}))["uri"],
              "untitled:Untitled-1");
}

TEST_F(UntitledNamesTest, AnExtensionDocumentThatComesFirstLeavesTheWindowTheNextNumber) {
    untitled_if_empty_ = false;
    create_window(true);
    if (!window_) {
        return;
    }
    EXPECT_EQ(run("anvil.docs.create", json::array({"plaintext", "first"}))["uri"],
              "untitled:Untitled-1");
    ASSERT_TRUE(wait_until([&] { return window_->open_document_count() == 1u; }));
    new_untitled();
    EXPECT_EQ(name(), "Untitled-2");
    EXPECT_EQ(run("anvil.docs.active")["uri"], "untitled:Untitled-2");
    EXPECT_FALSE(logger_->contains(core::LogLevel::warning, "do not see", "extensions"));
}

TEST_F(UntitledNamesTest, TheWindowPassesOverTheNumberOfADocumentThatAnExtensionNeverShowed) {
    create_window(true);
    if (!window_) {
        return;
    }
    EXPECT_EQ(run("anvil.docs.createHidden", json::array({"unseen"}))["uri"],
              "untitled:Untitled-2");
    ASSERT_EQ(window_->open_document_count(), 1u);
    new_untitled();
    EXPECT_EQ(name(), "Untitled-3");
    EXPECT_EQ(run("anvil.docs.active")["uri"], "untitled:Untitled-3");
}

TEST_F(UntitledNamesTest, ADocumentThatCannotBeSharedWithExtensionsIsLogged) {
    untitled_if_empty_ = false;
    create_window(true);
    if (!window_) {
        return;
    }
    const auto huge =
        write("huge.txt", std::string(exthost::DocumentsService::max_shared_bytes + 1, 'a'));
    ASSERT_TRUE(open(huge));
    EXPECT_TRUE(logger_->contains(core::LogLevel::warning, "too large", "extensions"));
}

namespace {

class AutoClosingWindowTest : public MainWindowTest {
protected:
    void open(const char* name, const std::string& content, bool with_extension_host = false) {
        create_window(with_extension_host);
        if (!window_) {
            return;
        }
        open_file(name, content);
    }
    void open_file(const char* name, const std::string& content) {
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write(name, content).string())));
        QApplication::processEvents();
        window_->view()->select_range(
            core::Selection::caret(window_->current_document()->text().size()));
    }
    std::string text() const {
        return window_->current_document()->text().to_string();
    }
    void backspace() {
        QKeyEvent press(QEvent::KeyPress, Qt::Key_Backspace, Qt::NoModifier);
        QApplication::sendEvent(window_->view(), &press);
    }
};

TEST_F(AutoClosingWindowTest, TypingInAFileGoesByThePairsOfItsLanguage) {
    open("a.cpp", "");
    type("{<");
    EXPECT_EQ(text(), "{<}");
    open_file("a.html", "");
    type("<!--");
    EXPECT_EQ(text(), "<!---->");
    open_file("a.txt", "");
    type("(\"");
    EXPECT_EQ(text(), "(\")");
}

TEST_F(AutoClosingWindowTest, TheSettingsTurnCompletingAndSurroundingOff) {
    settings_file_ = write("settings.json", R"j({"editor.autoClosingBrackets": "never",
        "editor.autoSurround": "never"})j");
    open("a.cpp", "");
    type("(\"");
    EXPECT_EQ(text(), "(\"\"");
    window_->view()->select_range({0, 1});
    type("{");
    EXPECT_EQ(text(), "{\"\"");
}

TEST_F(AutoClosingWindowTest, TheOvertypeAndDeleteSettingsApply) {
    settings_file_ = write("settings.json", R"j({"editor.autoClosingOvertype": "never",
        "editor.autoClosingDelete": "never"})j");
    open("a.cpp", "");
    type("(");
    backspace();
    EXPECT_EQ(text(), ")");
    window_->view()->select_range(core::Selection::caret(0));
    type("(x)");
    EXPECT_EQ(text(), "(x))");
}

TEST_F(AutoClosingWindowTest, TheAlwaysValuesApplyToClosingCharactersThatTypingDidNotInsert) {
    settings_file_ = write("settings.json", R"j({"editor.autoClosingOvertype": "always",
        "editor.autoClosingDelete": "always"})j");
    open("a.cpp", "()");
    window_->view()->select_range(core::Selection::caret(1));
    type(")");
    EXPECT_EQ(text(), "()");
    EXPECT_EQ(window_->current_document()->selections().primary(), core::Selection::caret(2));
    window_->view()->select_range(core::Selection::caret(1));
    backspace();
    EXPECT_EQ(text(), "");
}

TEST_F(AutoClosingWindowTest, AQuoteSettingAndACommentSettingApply) {
    settings_file_ = write("settings.json", R"j({"editor.autoClosingQuotes": "never",
        "editor.autoClosingComments": "never"})j");
    open("a.cpp", "");
    type("\"/*");
    EXPECT_EQ(text(), "\"/*");
}

TEST_F(AutoClosingWindowTest, BackspaceBetweenACompletedPairDeletesBoth) {
    open("a.cpp", "x");
    type("(");
    EXPECT_EQ(text(), "x()");
    backspace();
    EXPECT_EQ(text(), "x");
    type("[");
    window_->commands().execute("deleteLeft");
    EXPECT_EQ(text(), "x");
}

#ifdef ANVIL_TREE_SITTER

TEST_F(AutoClosingWindowTest, NoQuoteIsCompletedInACommentOfAHighlightedFile) {
    open("a.cpp", "// note ");
    ASSERT_TRUE(wait_until([&] {
        const auto highlighter = window_->view()->highlighter();
        return highlighter && !highlighter->spans(0).empty();
    }));
    type("'");
    EXPECT_EQ(text(), "// note '");

    open_file("b.cpp", "int x = ");
    ASSERT_TRUE(wait_until([&] {
        const auto highlighter = window_->view()->highlighter();
        return highlighter && !highlighter->spans(0).empty();
    }));
    type("'");
    EXPECT_EQ(text(), "int x = ''");
}

#endif

TEST_F(AutoClosingWindowTest, AnExtensionsLanguageConfigurationGivesAndReplacesPairs) {
    extension_dirs_ = {ANVIL_LANGUAGES_EXTENSION};
    open("a.fixture", "", true);
    if (!window_) {
        return;
    }
    type("$");
    EXPECT_EQ(text(), "$$");
    open_file("b.fixture", "");
    type("<%");
    EXPECT_EQ(text(), "<%%>");
    // The extension sets only the surrounding pairs of Python: its own pairs still close.
    open_file("a.py", "word");
    window_->view()->select_range({0, 4});
    type("$");
    EXPECT_EQ(text(), "$word$");
    open_file("b.py", "");
    type("(");
    EXPECT_EQ(text(), "()");
}

} // namespace

namespace {

class IndentationWindowTest : public AutoClosingWindowTest {
protected:
    void press(int key) {
        QKeyEvent event(QEvent::KeyPress, key, Qt::NoModifier);
        QApplication::sendEvent(window_->view(), &event);
    }
};

TEST_F(IndentationWindowTest, EnterIndentsByTheRulesOfTheLanguageOfTheFile) {
    open("a.cpp", "");
    type("{");
    press(Qt::Key_Return);
    EXPECT_EQ(text(), "{\n    \n}");
    open_file("a.py", "if x:");
    press(Qt::Key_Return);
    EXPECT_EQ(text(), "if x:\n    ");
    open_file("a.txt", "if x:");
    press(Qt::Key_Return);
    EXPECT_EQ(text(), "if x:\n");
}

TEST_F(IndentationWindowTest, TheSettingsDecideHowMuchIsIndentedAndWhetherBlanksAreTrimmed) {
    settings_file_ = write("settings.json", R"j({"editor.autoIndent": "keep",
        "editor.trimAutoWhitespace": false})j");
    open("a.cpp", "  {");
    press(Qt::Key_Return);
    press(Qt::Key_Return);
    EXPECT_EQ(text(), "  {\n  \n  ");
}

TEST_F(IndentationWindowTest, ATypedClosingBracketIsOutdented) {
    open("a.cpp", "{\n    x;\n    ");
    type("}");
    EXPECT_EQ(text(), "{\n    x;\n}");
}

TEST_F(IndentationWindowTest, AnExtensionsRulesForEnterApplyAndABadExpressionIsLogged) {
    extension_dirs_ = {ANVIL_LANGUAGES_EXTENSION};
    open("a.fixture", ">", true);
    if (!window_) {
        return;
    }
    press(Qt::Key_Return);
    EXPECT_EQ(text(), ">\n> ");
    EXPECT_EQ(std::ranges::count_if(logger_->entries(),
                                    [](const auto& entry) {
                                        return entry.message.find("does not compile") !=
                                               std::string::npos;
                                    }),
              1);
}

} // namespace

namespace {

TEST_F(IndentationWindowTest, BackspaceInIndentationFollowsTheSetting) {
    settings_file_ = write("settings.json", R"j({"editor.useTabStops": false})j");
    open("a.cpp", "        ");
    backspace();
    EXPECT_EQ(text(), "       ");
    window_->change_setting("editor.useTabStops", true);
    backspace();
    EXPECT_EQ(text(), "    ");
}

} // namespace

namespace {

class LineCommandsWindowTest : public AutoClosingWindowTest {
protected:
    void chord(int key, Qt::KeyboardModifiers modifiers) {
        window_->activateWindow();
        window_->view()->setFocus();
        QApplication::processEvents();
        QTest::keyClick(window_->view(), static_cast<Qt::Key>(key), modifiers);
        QApplication::processEvents();
    }
    std::size_t caret() const {
        return window_->current_document()->selections().primary().active;
    }
};

TEST_F(LineCommandsWindowTest, TheKeysDeleteALineAndInsertOneBelowAndAbove) {
    open("a.cpp", "int f() {\n}");
    window_->view()->select_range(core::Selection::caret(0));
    chord(Qt::Key_Return, Qt::ControlModifier);
    EXPECT_EQ(text(), "int f() {\n    \n}");
    chord(Qt::Key_K, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(text(), "int f() {\n}");
    window_->view()->select_range(core::Selection::caret(0));
    chord(Qt::Key_Return, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_EQ(text(), "\nint f() {\n}");
    EXPECT_EQ(caret(), 0u);
}

TEST_F(LineCommandsWindowTest, JoinAndSortRunAsCommands) {
    open("a.txt", "b\na\nc");
    window_->view()->select_range(core::Selection::caret(0));
    window_->commands().execute("editor.action.sortLinesAscending");
    EXPECT_EQ(text(), "a\nb\nc");
    window_->commands().execute("editor.action.sortLinesDescending");
    EXPECT_EQ(text(), "c\nb\na");
    window_->view()->select_range(core::Selection::caret(0));
    window_->commands().execute("editor.action.joinLines");
    EXPECT_EQ(text(), "c b\na");
}

} // namespace

namespace {

class ContextMenuWindowTest : public AutoClosingWindowTest {
protected:
    void open_active(const std::string& content) {
        open("a.txt", content);
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        QApplication::processEvents();
    }
    std::unique_ptr<QMenu> menu() {
        return window_->editor_context_menu();
    }
    // The entries of a menu: "-" for a separator.
    static QStringList entries(const QMenu& shown) {
        QStringList texts;
        for (const QAction* action : shown.actions()) {
            texts << (action->isSeparator() ? QStringLiteral("-") : action->text());
        }
        return texts;
    }
    void choose(const std::string& command) {
        const auto shown = menu();
        QAction* action = find_command_action(shown.get(), command);
        ASSERT_NE(action, nullptr) << command;
        ASSERT_TRUE(action->isEnabled()) << command;
        action->trigger();
        QApplication::processEvents();
    }
    // Runs `ask`, which opens a menu that keeps running until it is closed, and returns the entries
    // of the menu, or nothing when none opened.
    QStringList entries_opened_by(const std::function<void()>& ask) {
        QStringList texts;
        QTimer watcher;
        QObject::connect(&watcher, &QTimer::timeout, [&] {
            if (auto* shown = qobject_cast<QMenu*>(QApplication::activePopupWidget())) {
                texts = entries(*shown);
                if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
                    shown->grab().save(QString::fromUtf8(directory) + "/editor_context_menu.png");
                }
                shown->close();
            }
        });
        watcher.start(0);
        ask();
        QApplication::processEvents();
        return texts;
    }
    void right_click(ui::EditorView* view, std::size_t offset) {
        const QPoint position = view->cursor_rect(offset).center();
        QContextMenuEvent event(QContextMenuEvent::Mouse, position,
                                view->viewport()->mapToGlobal(position));
        QApplication::sendEvent(view->viewport(), &event);
    }
    const QStringList vscode_entries_{
        "Change All Occurrences\tCtrl+F2", "-", "Cut\tCtrl+X", "Copy\tCtrl+C", "Paste\tCtrl+V", "-",
        "Command Palette...\tCtrl+Shift+P"};
};

TEST_F(ContextMenuWindowTest, ARightClickOpensVsCodesEntriesWithTheirKeys) {
    open_active("one two");
    EXPECT_EQ(entries_opened_by([&] { right_click(window_->view(), 5); }), vscode_entries_);
    EXPECT_EQ(window_->current_document()->selections().primary(), core::Selection::caret(5));
}

TEST_F(ContextMenuWindowTest, ShiftF10OpensTheMenu) {
    open_active("one two");
    EXPECT_EQ(entries_opened_by(
                  [&] { QTest::keyClick(window_->view(), Qt::Key_F10, Qt::ShiftModifier); }),
              vscode_entries_);
}

TEST_F(ContextMenuWindowTest, TheEntriesCopyCutAndPaste) {
    open_active("one two");
    window_->view()->select_range({0, 3});
    choose("editor.action.clipboardCopyAction");
    EXPECT_EQ(QApplication::clipboard()->text(), "one");
    window_->view()->select_range({4, 7});
    choose("editor.action.clipboardCutAction");
    EXPECT_EQ(text(), "one ");
    EXPECT_EQ(QApplication::clipboard()->text(), "two");
    window_->view()->select_range(core::Selection::caret(0));
    choose("editor.action.clipboardPasteAction");
    EXPECT_EQ(text(), "twoone ");
}

TEST_F(ContextMenuWindowTest, ChangeAllOccurrencesSelectsTheWordEverywhereAsCtrlF2Does) {
    open_active("ab abc ab ab");
    window_->view()->select_range(core::Selection::caret(1));
    const std::vector<core::Selection> words{{0, 2}, {7, 9}, {10, 12}};
    choose("editor.action.changeAll");
    EXPECT_EQ(window_->current_document()->selections().all(), words);
    window_->view()->select_range(core::Selection::caret(1));
    window_->activateWindow();
    window_->view()->setFocus();
    QTest::keyClick(window_->view(), Qt::Key_F2, Qt::ControlModifier);
    EXPECT_EQ(window_->current_document()->selections().all(), words);
    type("z");
    EXPECT_EQ(text(), "z abc z z");
}

TEST_F(ContextMenuWindowTest, TheCommandPaletteEntryOpensThePalette) {
    open_active("one");
    ASSERT_TRUE(window_->command_palette()->isHidden());
    choose("workbench.action.showCommands");
    EXPECT_TRUE(window_->command_palette()->isVisible());
}

TEST_F(ContextMenuWindowTest, AnEntryLeavesAloneADocumentShownWhileTheMenuIsOpen) {
    open_active("first");
    window_->view()->select_range({0, 5});
    QApplication::clipboard()->setText("kept");
    const auto shown = menu();
    open_file("b.txt", "second");
    window_->view()->select_range({0, 6});
    for (const char* command : {"editor.action.clipboardCutAction",
                                "editor.action.clipboardPasteAction", "editor.action.changeAll"}) {
        find_command_action(shown.get(), command)->trigger();
    }
    EXPECT_EQ(text(), "second");
    EXPECT_EQ(QApplication::clipboard()->text(), "kept");
    // The palette is not about the text.
    find_command_action(shown.get(), "workbench.action.showCommands")->trigger();
    EXPECT_TRUE(window_->command_palette()->isVisible());
}

TEST_F(ContextMenuWindowTest, ARightClickInAnotherGroupActsOnThatGroup) {
    open_active("left");
    ui::EditorView* left = window_->view();
    window_->commands().execute("workbench.action.splitEditorRight");
    QApplication::processEvents();
    open_file("b.txt", "right");
    window_->view()->setFocus();
    QApplication::processEvents();
    ASSERT_NE(window_->view(), left);
    left->select_range({0, 4});
    window_->view()->setFocus();
    ASSERT_FALSE(entries_opened_by([&] { right_click(left, 2); }).isEmpty());
    EXPECT_EQ(window_->view(), left);
    choose("editor.action.clipboardCopyAction");
    EXPECT_EQ(QApplication::clipboard()->text(), "left");
}

} // namespace

namespace {

class HighlightWindowTest : public ContextMenuWindowTest {
protected:
    // The color behind the character at `offset`.
    QColor behind(std::size_t offset) {
        QApplication::processEvents();
        const QRect cell = window_->view()->cursor_rect(offset);
        return window_->view()->viewport()->grab().toImage().pixelColor(cell.x() + 3, cell.y() + 2);
    }
    // The colors behind the second match of a selected word, a bracket of the pair at the caret
    // and another occurrence of the word at the caret.
    std::array<QColor, 3> marks() {
        window_->view()->select_range({0, 3});
        const QColor selection = behind(5);
        window_->view()->select_range(core::Selection::caret(8));
        const QColor bracket = behind(11);
        window_->view()->select_range(core::Selection::caret(1));
        return {selection, bracket, behind(5)};
    }
    static constexpr const char* content_ = "foo foo (ab)\n\n";
};

TEST_F(HighlightWindowTest, TheEditorMarksMatchesBracketsAndWordsAndEachSettingTurnsOneOff) {
    open_active(content_);
    const std::array<QColor, 3> marked = marks();
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->view()->select_range(core::Selection::caret(1));
        window_->grab().save(QString::fromUtf8(directory) + "/highlights_word.png");
        window_->view()->select_range({0, 3});
        window_->grab().save(QString::fromUtf8(directory) + "/highlights_selection.png");
        window_->view()->select_range(core::Selection::caret(9));
        window_->grab().save(QString::fromUtf8(directory) + "/highlights_brackets.png");
    }
    window_.reset();

    settings_file_ = write("settings.json", R"j({"editor.selectionHighlight": false,
        "editor.matchBrackets": "never", "editor.occurrencesHighlight": "off"})j");
    open_active(content_);
    // The line of the caret has a color of its own only where nothing is selected.
    window_->view()->select_range(core::Selection::caret(13));
    const QColor unmarked = behind(5);
    const std::array<QColor, 3> off = marks();
    EXPECT_NE(off[0], marked[0]);
    EXPECT_NE(off[1], marked[1]);
    EXPECT_NE(off[2], marked[2]);
    EXPECT_EQ(off[0], unmarked);
}

TEST_F(HighlightWindowTest, TheFindBarOfTheEditorIsWhatTheSelectionHighlightGoesBy) {
    open_active(content_);
    window_->view()->select_range({0, 3});
    window_->find_bar()->open();
    window_->find_bar()->find_field()->setText("foo");
    QApplication::processEvents();
    window_->view()->select_range({0, 3});
    // The same search: the matches have the find bar's color alone.
    const QColor found = behind(5);
    window_->find_bar()->regex_button()->click();
    QApplication::processEvents();
    window_->view()->select_range({0, 3});
    EXPECT_NE(behind(5), found);
}

} // namespace

namespace {

class GuidesWindowTest : public ContextMenuWindowTest {
protected:
    // The color at column `column` of the shown line `line`, where a guide would be.
    QColor at(std::size_t line, int column) {
        QApplication::processEvents();
        ui::EditorView* view = window_->view();
        const QFontMetricsF metrics(view->font());
        const int x = static_cast<int>(view->cursor_rect(0).x() +
                                       column * metrics.horizontalAdvance(QLatin1Char(' ')));
        const int y = static_cast<int>(line) * view->line_height() + 1;
        return view->viewport()->grab().toImage().pixelColor(x, y);
    }
    // Whether line 2, which is blank, has a second guide, as a block that ends with a closing
    // line gives it and an off-side one does not.
    bool second_guide_on_the_blank_line() {
        const QColor second = at(2, 4);
        const QColor none = at(0, 4);
        return second != none;
    }
    static constexpr const char* content_ = "if a:\n        b\n\n    c\ntail";
};

TEST_F(GuidesWindowTest, TheEditorDrawsGuidesByTheLanguageOfTheFile) {
    open_active(content_);
    open_file("a.cpp", content_);
    EXPECT_NE(at(1, 4), at(0, 4));
    EXPECT_TRUE(second_guide_on_the_blank_line());
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/indent_guides.png");
    }
    open_file("b.py", content_);
    EXPECT_FALSE(second_guide_on_the_blank_line());
    // Plain text is off-side too.
    open_file("b.txt", content_);
    EXPECT_FALSE(second_guide_on_the_blank_line());
}

TEST_F(GuidesWindowTest, TheGuidesSettingTurnsThemOff) {
    settings_file_ = write("settings.json", R"j({"editor.guides.indentation": false})j");
    open_active(content_);
    open_file("a.cpp", content_);
    EXPECT_EQ(at(1, 4), at(0, 4));
}

} // namespace

namespace {

// A definition provider that answers as the test says: at once, or when it is told to.
class FakeDefinitions final : public core::DefinitionProvider {
public:
    using Links = std::vector<core::LocationLink>;

    core::RequestHandle provide_definition(const core::DocumentPosition& at,
                                           core::RequestCallback<Links> done) override {
        asked.push_back(at);
        if (answer) {
            done(*answer);
            return {};
        }
        pending = std::move(done);
        return core::RequestHandle([this] {
            ++cancels;
            if (pending) {
                std::exchange(pending, nullptr)(std::unexpected(core::RequestError::cancelled()));
            }
        });
    }

    void finish(Links links) {
        std::exchange(pending, nullptr)(std::move(links));
    }

    std::vector<core::DocumentPosition> asked;
    std::optional<Links> answer;
    core::RequestCallback<Links> pending;
    int cancels = 0;
};

class DefinitionWindowTest : public MainWindowTest {
protected:
    // A window with two documents, the first shown with its cursor in `beta`.
    void open_documents() {
        create_window();
        a_ = core::Uri::file(write("a.txt", "alpha beta\ngamma\n"));
        b_ = core::Uri::file(write("b.txt", "one\ntwo three\nfour\n"));
        ASSERT_TRUE(window_->open_file(QString::fromStdString(a_.path)));
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        window_->view()->select_range(core::Selection::caret(7));
        QApplication::processEvents();
    }

    std::shared_ptr<FakeDefinitions> provide(core::LanguageSelector selector = {
                                                 {.language = "*"}}) {
        const auto provider = std::make_shared<FakeDefinitions>();
        window_->definition_providers().add(std::move(selector), provider);
        return provider;
    }

    core::LocationLink in_b(std::size_t line, std::size_t column) const {
        return {.resource = b_, .range = {{line, column}, {line, column + 3}}};
    }

    void press_f12() {
        QTest::keyClick(window_->view(), Qt::Key_F12);
    }

    // Sends the mouse events of a click, or of the pointer resting, over the character at `offset`.
    void mouse_at(QEvent::Type type, std::size_t offset, Qt::KeyboardModifiers modifiers) {
        ui::EditorView* editor = window_->view();
        const QRect rect = editor->cursor_rect(offset);
        const QPoint point(rect.left() + editor->fontMetrics().averageCharWidth() / 2,
                           rect.center().y());
        const bool moving = type == QEvent::MouseMove;
        QMouseEvent event(type, QPointF(point), editor->viewport()->mapToGlobal(QPointF(point)),
                          moving ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                          modifiers);
        QApplication::sendEvent(editor->viewport(), &event);
    }
    void control_click(std::size_t offset) {
        mouse_at(QEvent::MouseButtonPress, offset, Qt::ControlModifier);
        mouse_at(QEvent::MouseButtonRelease, offset, Qt::ControlModifier);
    }
    void point_at(std::size_t offset, Qt::KeyboardModifiers modifiers = Qt::ControlModifier) {
        mouse_at(QEvent::MouseMove, offset, modifiers);
    }

    QString status() {
        return window_->status_bar().message();
    }

    core::Uri a_;
    core::Uri b_;
};

} // namespace

TEST_F(DefinitionWindowTest, F12GoesToTheOnlyDefinitionWithTheCursorAtItsStartAndBackReturns) {
    open_documents();
    const auto provider = provide();
    provider->answer = std::vector{in_b(1, 4)};
    const std::uint64_t version = window_->view()->document()->version();

    press_f12();

    ASSERT_EQ(provider->asked.size(), 1u);
    EXPECT_EQ(provider->asked[0].resource, a_);
    EXPECT_EQ(provider->asked[0].version, version);
    EXPECT_EQ(provider->asked[0].position, (core::Position{0, 7}));
    EXPECT_EQ(window_->current_uri(), b_);
    EXPECT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(8));
    EXPECT_TRUE(window_->view()->hasFocus());

    window_->commands().execute("workbench.action.navigateBack");
    EXPECT_EQ(window_->current_uri(), a_);
    EXPECT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(7));
}

TEST_F(DefinitionWindowTest, TheCursorGoesToTheSelectionOfALinkRatherThanItsRange) {
    open_documents();
    const auto provider = provide();
    core::LocationLink link = in_b(0, 0);
    link.range = {{0, 0}, {2, 4}};
    link.selection = core::Range{{1, 4}, {1, 7}};
    provider->answer = std::vector{link};

    window_->commands().execute("editor.action.revealDefinition");

    EXPECT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(8));
}

TEST_F(DefinitionWindowTest, DefinitionsOfAllProvidersAreListedAndTheChosenOneOpens) {
    open_documents();
    const auto first = provide();
    const auto second = provide();
    first->answer = std::vector{in_b(2, 1)};
    second->answer = std::vector{in_b(1, 4), in_b(2, 1)};

    press_f12();

    ASSERT_NE(window_->command_palette(), nullptr);
    ASSERT_TRUE(window_->command_palette()->isVisible());
    const auto& items = window_->command_palette()->items();
    ASSERT_EQ(items.size(), 2u) << "the same place of two providers is listed once";
    EXPECT_EQ(items[0].label, "b.txt:2");
    EXPECT_EQ(items[1].label, "b.txt:3");
    EXPECT_EQ(items[0].description, QString::fromStdString(scratch_.string()));
    EXPECT_EQ(window_->current_uri(), a_);

    window_->command_palette()->set_active_item(1);
    QTest::keyClick(window_->command_palette()->filter_field(), Qt::Key_Return);

    EXPECT_EQ(window_->current_uri(), b_);
    EXPECT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(15));
}

TEST_F(DefinitionWindowTest, WithNoDefinitionTheStatusBarSaysSo) {
    open_documents();
    press_f12();
    EXPECT_EQ(status(), "No definition found for 'beta'");

    const auto provider = provide();
    provider->answer = std::vector<core::LocationLink>{};
    window_->view()->select_range(core::Selection::caret(17));
    press_f12();
    EXPECT_EQ(status(), "No definition found");
    EXPECT_EQ(provider->asked.size(), 1u);
    EXPECT_EQ(window_->current_uri(), a_);
}

TEST_F(DefinitionWindowTest, ProvidersThatDoNotServeTheDocumentAreNotAsked) {
    open_documents();
    const auto elsewhere = provide({{.language = "python"}});
    const auto other_scheme = provide({{.scheme = "untitled"}});
    const auto matching = provide({{.pattern = std::string("**/a.txt")}});
    matching->answer = std::vector{in_b(1, 4)};

    press_f12();

    EXPECT_TRUE(elsewhere->asked.empty());
    EXPECT_TRUE(other_scheme->asked.empty());
    EXPECT_EQ(matching->asked.size(), 1u);
    EXPECT_EQ(window_->current_uri(), b_);
}

TEST_F(DefinitionWindowTest, ANewRequestCancelsTheOneUnderWay) {
    open_documents();
    const auto provider = provide();

    press_f12();
    ASSERT_TRUE(provider->pending);
    press_f12();

    EXPECT_EQ(provider->cancels, 1);
    EXPECT_EQ(provider->asked.size(), 2u);
    provider->finish({in_b(1, 4)});
    EXPECT_EQ(window_->current_uri(), b_);
}

TEST_F(DefinitionWindowTest, AnAnswerForADocumentThatChangedOrWentAwayIsDropped) {
    open_documents();
    const auto provider = provide();

    press_f12();
    type("x");
    provider->finish({in_b(1, 4)});
    EXPECT_EQ(window_->current_uri(), a_);
    EXPECT_NE(status(), "No definition found for 'beta'");

    press_f12();
    window_->commands().execute("workbench.action.files.newUntitledFile");
    provider->finish({in_b(1, 4)});
    EXPECT_NE(window_->current_uri(), b_);

    press_f12();
    provider->finish({});
    EXPECT_EQ(status(), "No definition found");
}

TEST_F(DefinitionWindowTest, AProviderThatIsRemovedIsNotAskedAgain) {
    open_documents();
    const auto provider = std::make_shared<FakeDefinitions>();
    provider->answer = std::vector{in_b(1, 4)};
    const auto id = window_->definition_providers().add({{.language = "*"}}, provider);
    ASSERT_TRUE(window_->definition_providers().remove(id));

    press_f12();

    EXPECT_TRUE(provider->asked.empty());
    EXPECT_EQ(window_->current_uri(), a_);
}

TEST_F(DefinitionWindowTest, TheMenuItemRunsTheCommandAndNeedsAnEditor) {
    untitled_if_empty_ = false;
    create_window();
    ASSERT_NE(menu_action("editor.action.revealDefinition"), nullptr);
    EXPECT_FALSE(menu_action("editor.action.revealDefinition")->isEnabled());

    open_documents();
    const auto provider = provide();
    provider->answer = std::vector{in_b(1, 4)};
    QAction* item = menu_action("editor.action.revealDefinition");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    item->trigger();

    EXPECT_EQ(window_->current_uri(), b_);
}

TEST_F(DefinitionWindowTest, TheEditorsMenuHasGoToDefinitionWhenAProviderServesTheDocument) {
    open_documents();
    const auto entries = [&] {
        const auto menu = window_->editor_context_menu();
        QStringList texts;
        for (const QAction* action : menu->actions()) {
            texts << (action->isSeparator() ? QStringLiteral("-") : action->text());
        }
        return texts;
    };
    EXPECT_EQ(entries().first(), "Change All Occurrences\tCtrl+F2");

    provide({{.language = "python"}});
    EXPECT_EQ(entries().first(), "Change All Occurrences\tCtrl+F2");

    provide();
    EXPECT_EQ(entries().first(2), (QStringList{"Go to Definition\tF12", "-"}));
}

TEST_F(DefinitionWindowTest, ThePlaceOfAnExtensionsProviderIsFoundThroughTheExtensionHost) {
    extension_dirs_ = {ANVIL_DEFINITION_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(
        window_->open_file(QString::fromStdString(write("self.txt", "self\nabcdef\n").string())));
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    ASSERT_TRUE(wait_until([&] { return window_->definition_providers().size() == 1; }));
    window_->view()->select_range(core::Selection::caret(2));

    press_f12();

    ASSERT_TRUE(wait_until(
        [&] { return window_->view()->document()->selections().primary().active == 6; }));
    EXPECT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(6));

    // What the host withdraws leaves the registry.
    window_->bridge().host()->language_features().clear();
    EXPECT_EQ(window_->definition_providers().size(), 0u);
}

TEST_F(DefinitionWindowTest, ClickingAWordWithControlGoesToItsDefinition) {
    open_documents();
    const auto provider = provide();
    provider->answer = std::vector{in_b(1, 4)};

    control_click(2);

    ASSERT_EQ(provider->asked.size(), 1u);
    EXPECT_EQ(provider->asked[0].position, (core::Position{0, 2}));
    EXPECT_EQ(window_->current_uri(), b_);
    EXPECT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(8));

    window_->commands().execute("workbench.action.navigateBack");
    EXPECT_EQ(window_->current_uri(), a_);
    EXPECT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(2));
}

TEST_F(DefinitionWindowTest, ClickingWithControlWhereThereIsNoDefinitionSaysSo) {
    open_documents();
    provide()->answer = std::vector<core::LocationLink>{};

    control_click(2);

    EXPECT_EQ(status(), "No definition found for 'alpha'");
    EXPECT_EQ(window_->current_uri(), a_);
}

TEST_F(DefinitionWindowTest, TheWordUnderThePointerIsLinkedWhileTheKeyIsHeldAndItHasADefinition) {
    open_documents();
    const auto provider = provide();
    provider->answer = std::vector{in_b(1, 4)};

    point_at(2, Qt::NoModifier);
    EXPECT_TRUE(provider->asked.empty());
    point_at(2);

    ASSERT_EQ(provider->asked.size(), 1u);
    EXPECT_EQ(window_->view()->definition_link(),
              (std::optional<std::pair<std::size_t, std::size_t>>{{0, 5}}));

    // Another word is another request, and the link of the first goes away at once.
    provider->answer = std::vector<core::LocationLink>{};
    point_at(8);
    EXPECT_EQ(provider->asked.size(), 2u);
    EXPECT_FALSE(window_->view()->definition_link().has_value());

    provider->answer = std::vector{in_b(1, 4)};
    point_at(8, Qt::NoModifier);
    EXPECT_FALSE(window_->view()->definition_link().has_value());
}

TEST_F(DefinitionWindowTest, TheLinkIsTheTextThatTheProviderSaysTheRequestWasMadeFor) {
    open_documents();
    const auto provider = provide();
    core::LocationLink link = in_b(1, 4);
    link.origin = core::Range{{0, 1}, {0, 8}};
    provider->answer = std::vector{link};

    point_at(2);

    EXPECT_EQ(window_->view()->definition_link(),
              (std::optional<std::pair<std::size_t, std::size_t>>{{1, 8}}));
}

TEST_F(DefinitionWindowTest, ALinkIsNotMarkedWhenThePointerMovedOnOrTheTextChangedBeforeTheAnswer) {
    open_documents();
    const auto provider = provide();

    point_at(2);
    point_at(8);
    EXPECT_EQ(provider->cancels, 1);
    EXPECT_EQ(provider->asked.size(), 2u);
    provider->finish({in_b(1, 4)});
    EXPECT_EQ(window_->view()->definition_link(),
              (std::optional<std::pair<std::size_t, std::size_t>>{{6, 10}}));

    point_at(2);
    window_->view()->replace_ranges({{0, 0, "x"}});
    provider->finish({in_b(1, 4)});
    EXPECT_FALSE(window_->view()->definition_link().has_value());
}

TEST_F(DefinitionWindowTest, ReleasingTheKeyEndsTheLinkAndItsRequest) {
    open_documents();
    const auto provider = provide();
    provider->answer = std::vector{in_b(1, 4)};
    point_at(2);
    ASSERT_TRUE(window_->view()->definition_link().has_value());
    provider->answer.reset();
    point_at(8);
    ASSERT_TRUE(provider->pending);

    QKeyEvent release(QEvent::KeyRelease, Qt::Key_Control, Qt::NoModifier);
    QApplication::sendEvent(window_->view(), &release);

    EXPECT_EQ(provider->cancels, 1);
    EXPECT_FALSE(window_->view()->definition_link().has_value());
}

TEST_F(DefinitionWindowTest, ADefinitionNearTheCursorIsAPlaceThatGoBackReturnsFrom) {
    open_documents();
    const auto provider = provide();
    core::LocationLink link;
    link.resource = a_;
    link.range = {{1, 0}, {1, 5}};
    provider->answer = std::vector{link};
    // The cursor is where the user moved it, which the history knows.
    QTest::keyClick(window_->view(), Qt::Key_Left);
    QTest::keyClick(window_->view(), Qt::Key_Right);
    ASSERT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(7));

    press_f12();
    ASSERT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(11));
    window_->commands().execute("workbench.action.navigateBack");

    EXPECT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(7));
}

TEST_F(DefinitionWindowTest, TheProvidersOfAHostThatStopsOrRestartsAreWithdrawn) {
    extension_dirs_ = {ANVIL_DEFINITION_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(wait_until([&] { return window_->definition_providers().size() == 1; }));

    std::filesystem::create_directories(scratch_ / "project");
    ASSERT_TRUE(window_->open_folder(scratch_ / "project"));
    EXPECT_EQ(window_->definition_providers().size(), 0u) << "the old host's provider is gone";
    ASSERT_TRUE(wait_until([&] { return window_->definition_providers().size() == 1; }));

    window_->bridge().host()->commands().execute("anvil.definition.die", "[]",
                                                 [](const exthost::CallResult&) {});
    EXPECT_TRUE(wait_until([&] { return !window_->bridge().running(); }));
    EXPECT_EQ(window_->definition_providers().size(), 0u);
}

namespace {

// A document symbol provider that answers as the test says: at once, or when it is told to.
class FakeSymbols final : public core::DocumentSymbolProvider {
public:
    using Symbols = std::vector<core::DocumentSymbol>;

    core::RequestHandle provide_document_symbols(const core::VersionedDocument& document,
                                                 core::RequestCallback<Symbols> done) override {
        asked.push_back(document);
        if (answer) {
            done(*answer);
            return {};
        }
        pending = std::move(done);
        return core::RequestHandle([this] {
            ++cancels;
            if (pending) {
                std::exchange(pending, nullptr)(std::unexpected(core::RequestError::cancelled()));
            }
        });
    }

    void finish(Symbols symbols) {
        std::exchange(pending, nullptr)(std::move(symbols));
    }

    std::vector<core::VersionedDocument> asked;
    std::optional<Symbols> answer;
    core::RequestCallback<Symbols> pending;
    int cancels = 0;
};

core::DocumentSymbol symbol_at(std::string name, std::size_t from, std::size_t to,
                               core::SymbolKind kind = core::SymbolKind::function,
                               std::vector<core::DocumentSymbol> children = {}) {
    return {.name = std::move(name),
            .kind = kind,
            .range = {{from, 0}, {to, 1}},
            .selection_range = {{from, 5}, {from, 8}},
            .children = std::move(children)};
}

class SymbolWindowTest : public MainWindowTest {
protected:
    // A window with a document of 200 lines, `line 0` to `line 199`, whose cursor is at its start.
    void open_document() {
        create_window();
        std::string lines;
        for (int line = 0; line < 200; ++line) {
            lines += "line " + std::to_string(line) + "\n";
        }
        uri_ = core::Uri::file(write("a.txt", lines));
        ASSERT_TRUE(window_->open_file(QString::fromStdString(uri_.path)));
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        window_->view()->select_range(core::Selection::caret(0));
        QApplication::processEvents();
    }

    std::shared_ptr<FakeSymbols> provide(core::LanguageSelector selector = {{.language = "*"}}) {
        const auto provider = std::make_shared<FakeSymbols>();
        window_->document_symbol_providers().add(std::move(selector), provider);
        return provider;
    }

    // Three symbols, the second with a child: `first` on line 10, `Second` on lines 100 to 119 and
    // `inner` in it, and `third` on line 150.
    static std::vector<core::DocumentSymbol> symbols() {
        return {symbol_at("first", 10, 19),
                symbol_at("Second", 100, 119, core::SymbolKind::class_,
                          {symbol_at("inner", 105, 110, core::SymbolKind::method)}),
                symbol_at("third", 150, 151, core::SymbolKind::variable)};
    }

    ui::QuickPick& palette() {
        return *window_->command_palette();
    }
    std::size_t offset_of(std::size_t line, std::size_t column) {
        return window_->view()->document()->text().offset_at({line, column});
    }
    core::Selection caret() {
        return window_->view()->document()->selections().primary();
    }
    std::vector<QString> labels() {
        std::vector<QString> result;
        for (const ui::QuickPickItem& item : palette().items()) {
            result.push_back(item.label);
        }
        return result;
    }
    void open_symbols() {
        window_->commands().execute("workbench.action.gotoSymbol");
    }

    core::Uri uri_;
};

} // namespace

TEST_F(SymbolWindowTest, TheCommandListsTheSymbolsInDocumentOrderWithTheirIconsAndContainers) {
    open_document();
    const auto provider = provide();
    provider->answer = symbols();

    open_symbols();

    ASSERT_TRUE(palette().isVisible());
    EXPECT_EQ(palette().filter_field()->text(), "@");
    ASSERT_EQ(provider->asked.size(), 1u);
    EXPECT_EQ(provider->asked[0].resource, uri_);
    EXPECT_EQ(labels(), (std::vector<QString>{"symbols (4)", "first", "Second", "inner", "third"}));
    const auto& items = palette().items();
    EXPECT_TRUE(items[0].separator);
    EXPECT_EQ(items[1].description, "");
    EXPECT_EQ(items[3].description, "Second");
    ASSERT_TRUE(items[2].icon.has_value());
    EXPECT_EQ(items[2].icon->dark.code, ui::symbol_glyph(core::SymbolKind::class_));
    EXPECT_EQ(items[2].icon->dark.color,
              window_->colors().color(ui::symbol_color_key(core::SymbolKind::class_)));
    EXPECT_EQ(items[3].icon->dark.code, ui::symbol_glyph(core::SymbolKind::method));
    EXPECT_EQ(items[4].icon->dark.code, ui::symbol_glyph(core::SymbolKind::variable));
    EXPECT_EQ(palette().filter_field()->placeholderText(), "Type the name of a symbol to go to.");
}

TEST_F(SymbolWindowTest, ThePlaceholderAndTheMenuItemAndTheKeyOpenTheList) {
    open_document();
    provide()->answer = symbols();

    QAction* item = menu_action("workbench.action.gotoSymbol");
    ASSERT_NE(item, nullptr);
    EXPECT_TRUE(item->isEnabled());
    item->trigger();
    EXPECT_TRUE(palette().isVisible());
    EXPECT_EQ(palette().filter_field()->text(), "@");
    palette().cancel();
    EXPECT_FALSE(palette().isVisible());

    QTest::keyClick(window_->view(), Qt::Key_O, Qt::ControlModifier | Qt::ShiftModifier);
    EXPECT_TRUE(palette().isVisible());
    EXPECT_EQ(palette().filter_field()->text(), "@");
    EXPECT_EQ(labels().size(), 5u);
}

TEST_F(SymbolWindowTest, MovingThroughTheListRevealsTheSymbolAndLeavesTheCursor) {
    open_document();
    provide()->answer = symbols();
    const int top = window_->view()->scroll_target().y();
    open_symbols();

    palette().set_active_item(2);

    EXPECT_GT(window_->view()->scroll_target().y(), top);
    const int line_height = window_->view()->line_height();
    const int viewport = window_->view()->viewport()->height();
    EXPECT_LE(std::abs(window_->view()->scroll_target().y() + (viewport - line_height) / 2 -
                       100 * line_height),
              line_height);
    EXPECT_EQ(caret(), core::Selection::caret(0));
}

TEST_F(SymbolWindowTest, EnterPutsTheCursorOnTheSymbolAndGoBackReturns) {
    open_document();
    provide()->answer = symbols();
    open_symbols();
    palette().set_active_item(3);

    QTest::keyClick(palette().filter_field(), Qt::Key_Return);

    EXPECT_FALSE(palette().isVisible());
    EXPECT_EQ(caret(), core::Selection::caret(offset_of(105, 5)));
    EXPECT_TRUE(window_->view()->hasFocus());

    window_->commands().execute("workbench.action.navigateBack");
    EXPECT_EQ(caret(), core::Selection::caret(0));
}

TEST_F(SymbolWindowTest, ASymbolNearTheCursorIsAPlaceThatGoBackReturnsFrom) {
    open_document();
    provide()->answer = std::vector<core::DocumentSymbol>{symbol_at("near", 3, 4)};
    // The cursor is where the user moved it, which the history knows.
    QTest::keyClick(window_->view(), Qt::Key_Right);
    ASSERT_EQ(caret(), core::Selection::caret(1));
    open_symbols();
    palette().set_active_item(1);

    QTest::keyClick(palette().filter_field(), Qt::Key_Return);
    ASSERT_EQ(caret(), core::Selection::caret(offset_of(3, 5)));
    window_->commands().execute("workbench.action.navigateBack");

    EXPECT_EQ(caret(), core::Selection::caret(1));
}

TEST_F(SymbolWindowTest, EscapeScrollsBackToWhereTheEditorWas) {
    open_document();
    provide()->answer = symbols();
    window_->view()->scroll_to({0, 40});
    const int before = window_->view()->scroll_target().y();
    open_symbols();
    palette().set_active_item(4);
    ASSERT_NE(window_->view()->scroll_target().y(), before);

    QTest::keyClick(palette().filter_field(), Qt::Key_Escape);

    EXPECT_FALSE(palette().isVisible());
    EXPECT_EQ(window_->view()->scroll_target().y(), before);
    EXPECT_EQ(caret(), core::Selection::caret(0));
}

TEST_F(SymbolWindowTest, TheSymbolAroundTheCursorIsTheOneToStartFrom) {
    open_document();
    provide()->answer = symbols();
    window_->view()->select_range(core::Selection::caret(offset_of(107, 2)));

    open_symbols();

    ASSERT_TRUE(palette().active_item().has_value());
    EXPECT_EQ(*palette().active_item(), 3u) << "inner, which is in Second";
    window_->view()->select_range(core::Selection::caret(offset_of(112, 0)));
    palette().cancel();
    open_symbols();
    EXPECT_EQ(*palette().active_item(), 2u);
}

TEST_F(SymbolWindowTest, TheListIsFilteredAsTheUserTypes) {
    open_document();
    provide()->answer = symbols();
    open_symbols();

    QTest::keyClicks(palette().filter_field(), "inn");

    const std::vector<std::size_t> shown = palette().shown_items();
    ASSERT_EQ(shown.size(), 1u);
    EXPECT_EQ(palette().items()[shown[0]].label, "inner");

    QTest::keyClicks(palette().filter_field(), "zzz");
    EXPECT_TRUE(palette().shown_items().empty());
}

TEST_F(SymbolWindowTest, TypingAtInGoToFileListsTheSymbolsAndDeletingItGoesBack) {
    open_document();
    const auto provider = provide();
    provider->answer = symbols();
    window_->commands().execute("workbench.action.quickOpen");
    ASSERT_TRUE(palette().isVisible());

    palette().filter_field()->setText("@thi");
    EXPECT_EQ(provider->asked.size(), 1u);
    EXPECT_EQ(labels().size(), 5u);
    EXPECT_EQ(palette().filter_field()->text(), "@thi");

    palette().filter_field()->setText("a");
    EXPECT_TRUE(window_->quick_open()->is_open());
    EXPECT_EQ(window_->view()->scroll_target().y(), 0);
}

TEST_F(SymbolWindowTest, ADocumentWithNoProviderSaysSoInTheList) {
    open_document();
    provide({{.language = "python"}});

    open_symbols();

    EXPECT_EQ(labels(), (std::vector<QString>{
                            "The active text editor does not provide symbol information."}));
    EXPECT_TRUE(palette().items()[0].disabled);
    QTest::keyClick(palette().filter_field(), Qt::Key_Return);
    EXPECT_TRUE(palette().isVisible()) << "a row that is not a symbol cannot be chosen";
}

TEST_F(SymbolWindowTest, NoSymbolsAndNoEditorAreSaidInTheList) {
    open_document();
    provide()->answer = std::vector<core::DocumentSymbol>{};
    open_symbols();
    EXPECT_EQ(labels(), (std::vector<QString>{"No editor symbols"}));
    palette().cancel();

    untitled_if_empty_ = false;
    create_window();
    open_symbols();
    EXPECT_FALSE(palette().isVisible()) << "the command needs an editor";
}

TEST_F(SymbolWindowTest, TheRequestIsCancelledWhenTheListIsLeftAndItsLateAnswerIsDropped) {
    open_document();
    const auto provider = provide();

    open_symbols();
    ASSERT_TRUE(provider->pending);
    EXPECT_TRUE(labels().empty());
    palette().cancel();
    EXPECT_EQ(provider->cancels, 1);

    open_symbols();
    window_->commands().execute("workbench.action.showCommands");
    EXPECT_EQ(provider->cancels, 2) << "another mode ends the list";
    EXPECT_FALSE(window_->command_palette()->items().empty());
}

TEST_F(SymbolWindowTest, AnAnswerThatArrivesWhileTheListIsOpenIsShown) {
    open_document();
    const auto provider = provide();
    open_symbols();

    provider->finish(symbols());

    EXPECT_EQ(labels().size(), 5u);
}

TEST_F(SymbolWindowTest, TheSymbolsOfAnExtensionsProviderComeThroughTheExtensionHost) {
    extension_dirs_ = {ANVIL_SYMBOLS_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(window_->open_file(
        QString::fromStdString(write("tree.txt", "tree text\nsecond\nthird\nfourth\n").string())));
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    ASSERT_TRUE(wait_until([&] { return window_->document_symbol_providers().size() == 1; }));

    open_symbols();

    ASSERT_TRUE(wait_until([&] { return palette().items().size() == 3; }));
    EXPECT_EQ(labels(), (std::vector<QString>{"symbols (2)", "Outer", "method"}));
    EXPECT_EQ(palette().items()[2].description, "Outer");
    EXPECT_EQ(palette().items()[2].icon->dark.code, ui::symbol_glyph(core::SymbolKind::method));
    palette().set_active_item(2);
    QTest::keyClick(palette().filter_field(), Qt::Key_Return);
    EXPECT_EQ(window_->view()->document()->selections().primary(),
              core::Selection::caret(window_->view()->document()->text().offset_at({1, 2})));

    // What the host withdraws leaves the registry.
    window_->bridge().host()->language_features().clear();
    EXPECT_EQ(window_->document_symbol_providers().size(), 0u);
}

namespace {

// A window with the sidebar and the panel open, so that a key that moves the focus between
// widgets has somewhere to move it, and a document that holds `foo.co` on its second line with
// the caret at its end: suggestions for the word `co` that starts at column 4.
class SuggestWindowTest : public MainWindowTest {
protected:
    static constexpr std::size_t word_start = 4;

    void open_document(const std::string& first_lines = "first line\n") {
        create_window();
        window_->workbench()->set_visible(Part::sidebar, true);
        window_->workbench()->set_visible(Part::panel, true);
        std::string text = first_lines + "foo.co\n";
        for (int line = 0; line < 60; ++line) {
            text += "line " + std::to_string(line) + "\n";
        }
        uri_ = core::Uri::file(write("a.txt", text));
        ASSERT_TRUE(window_->open_file(QString::fromStdString(uri_.path)));
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        caret_at(first_line_count(first_lines), 6);
    }

    static std::size_t first_line_count(const std::string& lines) {
        return static_cast<std::size_t>(std::count(lines.begin(), lines.end(), '\n'));
    }

    void caret_at(std::size_t line, std::size_t column) {
        const auto& text = window_->view()->document()->text();
        window_->view()->select_range(core::Selection::caret(text.offset_at({line, column})));
        QApplication::processEvents();
    }

    static ui::Suggestion suggestion(const std::string& label, int kind = 4,
                                     const QString& detail = {}) {
        ui::Suggestion result;
        result.item.label = label;
        result.item.kind = kind;
        result.item.range_start = word_start;
        result.detail = detail;
        return result;
    }

    std::vector<ui::Suggestion> console_suggestions() {
        return {suggestion("toString", 0, "(): string"), suggestion("console", 4, "Console"),
                suggestion("constructor", 5, "Function"), suggestion("Color", 19)};
    }

    ui::SuggestWidget& list() {
        return *window_->suggest_widget();
    }
    void open_list(std::vector<ui::Suggestion> suggestions) {
        list().open(*window_->view(), std::move(suggestions));
        QApplication::processEvents();
    }
    void key(Qt::Key code, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QTest::keyClick(window_->view(), code, modifiers);
    }
    std::string text() {
        return window_->view()->document()->text().to_string();
    }
    // The line of the word, which the tests edit.
    std::string word_line() {
        return window_->view()->document()->text().line(1);
    }
    // Where the line of the caret is, in the coordinates of the window.
    QRect line_in_window(std::size_t line, std::size_t column) {
        const auto& text = window_->view()->document()->text();
        const QRect rect = window_->view()->cursor_rect(text.offset_at({line, column}));
        return {window_->view()->viewport()->mapTo(window_.get(), rect.topLeft()), rect.size()};
    }
    // The color of the pixel at `point` of the list, as it is drawn.
    QColor pixel(const QPoint& point) {
        return list().grab().toImage().pixelColor(point);
    }
    QPoint row_center(std::size_t row, int from_right = 6) {
        const int height = list().row_size();
        return {list().width() - from_right - 1, 1 + static_cast<int>(row) * height + height / 2};
    }
    bool row_has_ink_at_right(std::size_t row, const QColor& background) {
        const QImage image = list().grab().toImage();
        const int height = list().row_size();
        const int top = 1 + static_cast<int>(row) * height;
        for (int y = top; y < top + height; ++y) {
            for (int x = list().width() * 6 / 10; x < list().width() - 12; ++x) {
                if (image.pixelColor(x, y) != background) {
                    return true;
                }
            }
        }
        return false;
    }

    core::Uri uri_;
};

} // namespace

TEST_F(SuggestWindowTest, TheListOpensBelowTheLineWithTheWordsSuggestionsAndTheFirstSelected) {
    open_document();
    open_list(console_suggestions());

    ASSERT_TRUE(list().isVisible());
    EXPECT_TRUE(list().is_open());
    // The typed `co` leaves the three suggestions that start a word with it, in the order of the
    // core's filter, which prefers the case that was typed.
    EXPECT_EQ(list().shown(), (std::vector<std::size_t>{1, 2, 3}));
    EXPECT_EQ(list().selected(), std::optional<std::size_t>(1));
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(0));
    EXPECT_EQ(list().label_highlights(0), (std::vector<core::MatchRange>{{0, 2}}));

    const QRect line = line_in_window(1, word_start);
    EXPECT_EQ(list().geometry().top(), line.bottom() + 1);
    EXPECT_EQ(list().height(), 3 * list().row_size() + 2);
    // The label of a suggestion starts under the word it replaces.
    EXPECT_NEAR(list().geometry().left() + 22, line.left(), 1);
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(SuggestWindowTest, TheListOpensAboveTheLineWhenThereIsNoRoomBelow) {
    open_document();
    window_->workbench()->set_visible(Part::panel, false);
    QApplication::processEvents();
    // The line at the bottom of the editor has no room below it for twelve rows.
    const auto last = static_cast<std::size_t>(
        window_->view()->viewport()->height() / window_->view()->line_height() - 1);
    ASSERT_GT(last, 14u);
    window_->view()->select_range(
        core::Selection::caret(window_->view()->document()->text().offset_at({last, 1})));
    std::vector<ui::Suggestion> many;
    for (int i = 0; i < 12; ++i) {
        ui::Suggestion item = suggestion("l" + std::to_string(i), 4);
        item.item.range_start = 0;
        many.push_back(std::move(item));
    }
    open_list(std::move(many));

    ASSERT_TRUE(list().isVisible());
    EXPECT_EQ(list().visible_rows(), 12);
    EXPECT_EQ(list().geometry().bottom() + 1, line_in_window(last, 0).top());
}

TEST_F(SuggestWindowTest, WithRoomOnNeitherSideTheListShowsFewerRowsOnTheLargerSide) {
    open_document();
    window_->workbench()->set_visible(Part::panel, false);
    window_->resize(window_->width(), 380);
    QApplication::processEvents();
    std::vector<ui::Suggestion> many;
    for (int i = 0; i < 12; ++i) {
        ui::Suggestion item = suggestion("l" + std::to_string(i), 4);
        item.item.range_start = 0;
        many.push_back(std::move(item));
    }
    caret_at(8, 1);
    open_list(std::move(many));

    ASSERT_TRUE(list().isVisible());
    // About 200 pixels fit above the line and about 150 below it.
    EXPECT_LT(list().visible_rows(), 12);
    EXPECT_GT(list().visible_rows(), 5);
    EXPECT_GE(list().geometry().top(), 0);
    EXPECT_LE(list().geometry().bottom(), line_in_window(8, 0).top());
}

TEST_F(SuggestWindowTest, TheListIsDrawnInTheColorsOfTheTheme) {
    open_document();
    window_->colors().set_colors({{"editorSuggestWidget.background", QColor("#102030")},
                                  {"editorSuggestWidget.selectedBackground", QColor("#405060")},
                                  {"editorSuggestWidget.foreground", QColor("#a0b0c0")},
                                  {"editorSuggestWidget.border", QColor("#ff0000")}});
    open_list(console_suggestions());

    EXPECT_EQ(pixel(row_center(0)), QColor("#405060"));
    EXPECT_EQ(pixel(row_center(1)), QColor("#102030"));
    EXPECT_EQ(pixel({0, list().height() / 2}), QColor("#ff0000"));
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/suggest_widget_window.png");
        list().grab().save(QString::fromUtf8(directory) + "/suggest_widget.png");
    }
}

TEST_F(SuggestWindowTest, OnlyTheSelectedRowShowsItsDetail) {
    open_document();
    open_list(console_suggestions());
    const QColor background = window_->colors().color("editorSuggestWidget.background");
    const QColor selected = window_->colors().color("editorSuggestWidget.selectedBackground");

    EXPECT_TRUE(row_has_ink_at_right(0, selected));
    EXPECT_FALSE(row_has_ink_at_right(1, background));
    list().select_next();
    EXPECT_FALSE(row_has_ink_at_right(0, background));
    EXPECT_TRUE(row_has_ink_at_right(1, selected));
}

TEST_F(SuggestWindowTest, TheIconOfAKindHasTheColorOfItsKey) {
    open_document();
    window_->colors().set_colors({{"symbolIcon.classForeground", QColor("#ff00ff")},
                                  {"editorSuggestWidget.background", QColor("#000000")}});
    open_list({suggestion("console", 4), suggestion("constructor", 5)});
    ASSERT_EQ(list().shown().size(), 2u);

    // The row that is not selected, of a class, draws its icon in the color of the class, with
    // some pixels the color itself and the others blended with the background.
    const auto magenta_pixels = [&](std::size_t row) {
        const QImage image = list().grab().toImage();
        const int height = list().row_size();
        int count = 0;
        for (int y = 1 + static_cast<int>(row) * height;
             y < 1 + (static_cast<int>(row) + 1) * height; ++y) {
            for (int x = 1; x < 22; ++x) {
                const QColor color = image.pixelColor(x, y);
                count += color.red() > 200 && color.blue() > 200 && color.green() < 60 ? 1 : 0;
            }
        }
        return count;
    };
    EXPECT_GT(magenta_pixels(1), 5);
    EXPECT_EQ(magenta_pixels(0), 0) << "a variable does not take the color of a class";
}

TEST_F(SuggestWindowTest, TheMatchedCharactersHaveTheHighlightColorAndTheOthersTheTextColor) {
    open_document();
    window_->colors().set_colors({{"editorSuggestWidget.background", QColor("#000000")},
                                  {"editorSuggestWidget.foreground", QColor("#0000ff")},
                                  {"editorSuggestWidget.highlightForeground", QColor("#00ff00")}});
    open_list({suggestion("console"), suggestion("constructor")});
    ASSERT_EQ(list().shown().size(), 2u);

    // In the row that is not selected, the label has the two characters that `co` matched in the
    // highlight color, and the rest in the text color.
    const QImage image = list().grab().toImage();
    const int height = list().row_size();
    int green = 0;
    int blue = 0;
    for (int y = 1 + height; y < 1 + 2 * height; ++y) {
        for (int x = 22; x < 22 + 2 * window_->view()->char_width(); ++x) {
            green += image.pixelColor(x, y).green() > 200 ? 1 : 0;
        }
        for (int x = 22 + 2 * window_->view()->char_width();
             x < 22 + 6 * window_->view()->char_width(); ++x) {
            const QColor color = image.pixelColor(x, y);
            blue += color.blue() > 200 && color.green() < 60 ? 1 : 0;
            green += color.green() > 200 ? 1 : 0;
        }
    }
    EXPECT_GT(green, 10);
    EXPECT_GT(blue, 10);
}

TEST_F(SuggestWindowTest, TypingFiltersAndOrdersTheListAndTheEditorKeepsTheFocus) {
    open_document();
    open_list(console_suggestions());
    ASSERT_EQ(list().shown().size(), 3u);

    type("n");
    EXPECT_EQ(word_line(), "foo.con");
    EXPECT_EQ(list().shown(), (std::vector<std::size_t>{1, 2}));
    EXPECT_EQ(list().label_highlights(0), (std::vector<core::MatchRange>{{0, 3}}));
    EXPECT_EQ(QApplication::focusWidget(), window_->view());

    type("s");
    EXPECT_EQ(list().shown(), (std::vector<std::size_t>{1, 2}));

    // Deleting a character matches more again.
    key(Qt::Key_Backspace);
    key(Qt::Key_Backspace);
    EXPECT_EQ(list().shown(), (std::vector<std::size_t>{1, 2, 3}));
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(SuggestWindowTest, TheListClosesWhenNothingIsLeft) {
    open_document();
    open_list(console_suggestions());
    QSignalSpy closed(&list(), &ui::SuggestWidget::dismissed);

    type("z");

    EXPECT_FALSE(list().is_open());
    EXPECT_FALSE(list().isVisible());
    EXPECT_EQ(closed.count(), 1);
    EXPECT_EQ(word_line(), "foo.coz");
}

TEST_F(SuggestWindowTest, OpeningWithNothingThatMatchesShowsNothing) {
    open_document();
    caret_at(1, 6);
    window_->view()->select_range(
        core::Selection::caret(window_->view()->document()->text().offset_at({1, 6})));
    type("z");
    open_list(console_suggestions());

    EXPECT_FALSE(list().is_open());
    EXPECT_FALSE(list().isVisible());
}

TEST_F(SuggestWindowTest, TheArrowKeysMoveTheSelectionAndWrapAround) {
    open_document();
    open_list(console_suggestions());
    const std::size_t line_before =
        window_->view()
            ->document()
            ->text()
            .position_at(window_->view()->document()->selections().primary().active)
            .line;

    key(Qt::Key_Down);
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(1));
    key(Qt::Key_Down);
    key(Qt::Key_Down);
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(0));
    key(Qt::Key_Up);
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(2));
    key(Qt::Key_Up);
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(1));
    // The caret stayed where it was, and the list stayed open.
    EXPECT_TRUE(list().isVisible());
    EXPECT_EQ(window_->view()
                  ->document()
                  ->text()
                  .position_at(window_->view()->document()->selections().primary().active)
                  .line,
              line_before);
}

TEST_F(SuggestWindowTest, PageUpAndPageDownMoveAPageAndStopAtTheEnds) {
    open_document();
    std::vector<ui::Suggestion> many;
    for (int i = 0; i < 30; ++i) {
        many.push_back(suggestion("co" + std::string(i < 10 ? "0" : "") + std::to_string(i)));
    }
    open_list(std::move(many));
    ASSERT_EQ(list().shown().size(), 30u);
    EXPECT_EQ(list().visible_rows(), 12);

    key(Qt::Key_PageDown);
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(11));
    key(Qt::Key_PageDown);
    key(Qt::Key_PageDown);
    key(Qt::Key_PageDown);
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(29));
    key(Qt::Key_PageUp);
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(18));
    for (int i = 0; i < 5; ++i) {
        key(Qt::Key_PageUp);
    }
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(0));
}

TEST_F(SuggestWindowTest, EnterAndTabAcceptTheSelectedSuggestionAndNothingIsTyped) {
    open_document();
    open_list(console_suggestions());
    QSignalSpy accepted(&list(), &ui::SuggestWidget::accepted);
    key(Qt::Key_Down);

    key(Qt::Key_Return);

    ASSERT_EQ(accepted.count(), 1);
    EXPECT_EQ(accepted.at(0).at(0).toULongLong(), 2u);
    EXPECT_FALSE(list().is_open());
    EXPECT_EQ(word_line(), "foo.co");

    open_list(console_suggestions());
    key(Qt::Key_Tab);
    ASSERT_EQ(accepted.count(), 2);
    EXPECT_EQ(accepted.at(1).at(0).toULongLong(), 1u);
    EXPECT_FALSE(list().is_open());
    EXPECT_EQ(word_line(), "foo.co");
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(SuggestWindowTest, EscapeClosesTheListAndLeavesTheText) {
    open_document();
    open_list(console_suggestions());
    QSignalSpy accepted(&list(), &ui::SuggestWidget::accepted);

    key(Qt::Key_Escape);

    EXPECT_FALSE(list().is_open());
    EXPECT_FALSE(list().isVisible());
    EXPECT_EQ(accepted.count(), 0);
    EXPECT_EQ(word_line(), "foo.co");
}

TEST_F(SuggestWindowTest, WithoutTheListTheKeysAreTheEditors) {
    open_document();
    caret_at(1, 3);
    key(Qt::Key_Down);
    EXPECT_EQ(window_->view()
                  ->document()
                  ->text()
                  .position_at(window_->view()->document()->selections().primary().active)
                  .line,
              2u);
    key(Qt::Key_Tab);
    EXPECT_GT(window_->view()->document()->text().line(2).size(), 6u) << "Tab indents";
}

TEST_F(SuggestWindowTest, ASingleSuggestionLeavesTheArrowKeysToTheEditor) {
    open_document();
    open_list({suggestion("console")});
    ASSERT_TRUE(list().isVisible());

    key(Qt::Key_Up);

    // The caret moved up, off the line, which closes the list.
    EXPECT_FALSE(list().is_open());
    EXPECT_EQ(window_->view()
                  ->document()
                  ->text()
                  .position_at(window_->view()->document()->selections().primary().active)
                  .line,
              0u);
}

TEST_F(SuggestWindowTest, AClickOnARowSelectsAndAcceptsItAndTheEditorKeepsTheFocus) {
    open_document();
    open_list(console_suggestions());
    QSignalSpy accepted(&list(), &ui::SuggestWidget::accepted);

    const int height = list().row_size();
    QTest::mouseClick(list().list()->viewport(), Qt::LeftButton, Qt::NoModifier,
                      QPoint(40, 2 * height + height / 2 - 1));

    ASSERT_EQ(accepted.count(), 1);
    EXPECT_EQ(accepted.at(0).at(0).toULongLong(), 3u);
    EXPECT_FALSE(list().is_open());
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(SuggestWindowTest, TheListClosesWhenTheCaretGoesBeforeTheStartOfTheWord) {
    open_document();
    open_list(console_suggestions());

    caret_at(1, 3);

    EXPECT_FALSE(list().is_open());
}

TEST_F(SuggestWindowTest, TheListClosesWhenTheCaretMovesToAnotherLine) {
    open_document();
    open_list(console_suggestions());

    // Past the start of the word, so that only the line tells the two places apart.
    caret_at(2, 5);

    EXPECT_FALSE(list().is_open());
}

TEST_F(SuggestWindowTest, TheListClosesWhenTheSelectionIsMoreThanACaret) {
    open_document();
    open_list(console_suggestions());
    const auto& text = window_->view()->document()->text();

    window_->view()->select_range({text.offset_at({1, 5}), text.offset_at({1, 6})});

    EXPECT_FALSE(list().is_open());
}

TEST_F(SuggestWindowTest, TheListStaysWithSeveralCursorsAndGoesByThePrimaryOne) {
    open_document();
    open_list(console_suggestions());
    const auto& text = window_->view()->document()->text();

    window_->view()->select_ranges({core::Selection::caret(text.offset_at({2, 5})),
                                    core::Selection::caret(text.offset_at({1, 6}))},
                                   1);

    EXPECT_TRUE(list().is_open());
    EXPECT_EQ(list().shown().size(), 3u);
    // The primary cursor going to another line closes it, whatever the other cursors do.
    window_->view()->select_ranges({core::Selection::caret(text.offset_at({1, 6})),
                                    core::Selection::caret(text.offset_at({2, 5}))},
                                   1);
    EXPECT_FALSE(list().is_open());
}

TEST_F(SuggestWindowTest, TheListClosesWhenItsEditorIsDeleted) {
    open_document();
    auto* editor = new ui::EditorView(window_.get());
    editor->resize(300, 200);
    editor->show();
    auto document = std::make_shared<core::Document>(core::Text::from_utf8("foo.co\n").value());
    editor->set_document(document);
    editor->select_range(core::Selection::caret(document->text().offset_at({0, 6})));
    list().open(*editor, console_suggestions());
    ASSERT_TRUE(list().is_open());
    QSignalSpy closed(&list(), &ui::SuggestWidget::dismissed);

    delete editor;

    EXPECT_FALSE(list().is_open());
    EXPECT_FALSE(list().isVisible());
    EXPECT_EQ(closed.count(), 1);
}

TEST_F(SuggestWindowTest, TheListClosesWhenAnotherWidgetTakesTheFocus) {
    open_document();
    open_list(console_suggestions());

    window_->command_palette()->open();
    QApplication::processEvents();

    EXPECT_FALSE(list().is_open());
}

TEST_F(SuggestWindowTest, TheListClosesWhenAnotherDocumentIsShown) {
    open_document();
    open_list(console_suggestions());

    // A document with the same text and the caret in the same place, so that only the document
    // tells it from the one the suggestions were asked for.
    auto other = std::make_shared<core::Document>(window_->view()->document()->text());
    ASSERT_TRUE(other->set_selections(
        core::SelectionSet::from({core::Selection::caret(other->text().offset_at({1, 6}))})));
    window_->view()->set_document(other);
    QApplication::processEvents();

    EXPECT_FALSE(list().is_open());
}

TEST_F(SuggestWindowTest, TheListFollowsTheLineWhenTheEditorScrollsAndHidesWithIt) {
    open_document();
    open_list(console_suggestions());
    const int top = list().geometry().top();
    const int step = window_->view()->line_height();

    window_->view()->verticalScrollBar()->setValue(step);
    QApplication::processEvents();
    EXPECT_EQ(list().geometry().top(), top - step);

    // Far enough that the line is gone.
    window_->view()->verticalScrollBar()->setValue(5 * step);
    QApplication::processEvents();
    EXPECT_FALSE(list().isVisible());
    EXPECT_TRUE(list().is_open());

    window_->view()->verticalScrollBar()->setValue(0);
    QApplication::processEvents();
    EXPECT_TRUE(list().isVisible());
    EXPECT_EQ(list().geometry().top(), top);
}

TEST_F(SuggestWindowTest, TheListFollowsTheCaretWhenTheWindowChangesSize) {
    open_document();
    open_list(console_suggestions());

    window_->resize(1300, 900);
    QApplication::processEvents();

    EXPECT_EQ(list().geometry().top(), line_in_window(1, word_start).bottom() + 1);
    EXPECT_LE(list().geometry().right(), window_->width());
}

TEST_F(SuggestWindowTest, TheSizesFollowTheZoom) {
    open_document();
    open_list(console_suggestions());
    EXPECT_EQ(list().width(), ui::SuggestWidget::default_width);

    window_->change_setting("window.zoomLevel", 2);
    QApplication::processEvents();

    EXPECT_EQ(list().width(), window_->zoom().scaled(ui::SuggestWidget::default_width));
    EXPECT_GT(list().width(), ui::SuggestWidget::default_width);
}

TEST_F(SuggestWindowTest, TheKeysOfTheListAreCommandsThatAnExtensionCouldBind) {
    open_document();
    for (const std::string id :
         {"acceptSelectedSuggestion", "hideSuggestWidget", "selectNextSuggestion",
          "selectPrevSuggestion", "selectNextPageSuggestion", "selectPrevPageSuggestion",
          "selectFirstSuggestion", "selectLastSuggestion"}) {
        EXPECT_NE(window_->commands().find(id), nullptr) << id;
    }
    open_list(console_suggestions());
    window_->commands().execute("selectLastSuggestion");
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(2));
    window_->commands().execute("selectFirstSuggestion");
    EXPECT_EQ(list().selected_row(), std::optional<std::size_t>(0));
    window_->commands().execute("hideSuggestWidget");
    EXPECT_FALSE(list().is_open());
}

TEST_F(SuggestWindowTest, ASuggestionThatWasPreselectedIsTheFirstSelected) {
    open_document();
    std::vector<ui::Suggestion> items = {suggestion("console"), suggestion("constructor")};
    items[1].item.preselect = true;
    open_list(std::move(items));
    // Both match `co` equally well, and the second was asked to be selected.
    EXPECT_EQ(list().selected(), std::optional<std::size_t>(1));
}

TEST_F(SuggestWindowTest, AFewThousandSuggestionsAreFilteredWithinAKeystroke) {
    open_document();
    std::vector<ui::Suggestion> many;
    for (int i = 0; i < 5000; ++i) {
        many.push_back(
            suggestion("co" + std::string(i % 7 == 0 ? "n" : "x") + "Value" + std::to_string(i)));
    }
    open_list(std::move(many));
    ASSERT_TRUE(list().isVisible());
    EXPECT_EQ(list().shown().size(), 5000u);

    const auto start = std::chrono::steady_clock::now();
    type("n");
    const auto elapsed = std::chrono::steady_clock::now() - start;

    EXPECT_EQ(list().shown().size(), 715u);
    // A debug build is several times slower than the release one that the issue is about, where
    // this takes a few milliseconds; the bound only catches a cost that grows with the rows.
    EXPECT_LT(std::chrono::duration_cast<std::chrono::milliseconds>(elapsed).count(), 1000);
}

namespace {

// A completion provider that answers when the test says so, and notes what it was asked.
class FakeCompletions final : public core::CompletionProvider {
public:
    explicit FakeCompletions(std::vector<std::string> triggers = {})
        : triggers_(std::move(triggers)) {}
    // An answer that never came holds the search, which holds the provider.
    ~FakeCompletions() override {
        pending.clear();
    }

    const std::vector<std::string>& trigger_characters() const override {
        return triggers_;
    }

    core::RequestHandle
    provide_completion_items(const core::DocumentPosition& at,
                             const core::CompletionContext& context,
                             core::RequestCallback<core::CompletionList> done) override {
        asked.push_back({at, context});
        const std::size_t index = pending.size();
        pending.push_back(std::move(done));
        return core::RequestHandle([this, index] {
            ++cancels;
            if (pending[index]) {
                std::exchange(pending[index],
                              nullptr)(std::unexpected(core::RequestError::cancelled()));
            }
        });
    }

    void reply(std::size_t index, core::CompletionList list) {
        ASSERT_TRUE(pending[index]);
        std::exchange(pending[index], nullptr)(std::move(list));
    }
    void fail(std::size_t index) {
        std::exchange(pending[index], nullptr)(std::unexpected(core::RequestError::failed("no")));
    }

    std::vector<std::pair<core::DocumentPosition, core::CompletionContext>> asked;
    std::vector<core::RequestCallback<core::CompletionList>> pending;
    int cancels = 0;

private:
    std::vector<std::string> triggers_;
};

class CompletionWindowTest : public MainWindowTest {
protected:
    // A window with the sidebar and the panel open, and a document whose caret is at its end.
    //
    // The words of the documents are off unless the test turns them on, because they are
    // items of the list as well.
    void open_document(const std::string& text) {
        if (settings_file_.empty()) {
            settings_file_ = write("settings.json", R"j({"editor.wordBasedSuggestions": "off"})j");
        }
        create_window();
        window_->workbench()->set_visible(Part::sidebar, true);
        window_->workbench()->set_visible(Part::panel, true);
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", text).string())));
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        const auto& content = window_->view()->document()->text();
        window_->view()->select_range(core::Selection::caret(content.size()));
        QApplication::processEvents();
    }

    std::shared_ptr<FakeCompletions> provide(std::vector<std::string> triggers = {},
                                             core::LanguageSelector selector = {
                                                 {.language = "*"}}) {
        const auto provider = std::make_shared<FakeCompletions>(std::move(triggers));
        window_->completion_providers().add(std::move(selector), provider);
        return provider;
    }

    // Items of the word that was before the caret when they were asked for: from `from` to `to` on
    // `line`.
    static core::CompletionList items(std::vector<std::string> labels, std::size_t line,
                                      std::size_t from, std::size_t to, bool incomplete = false,
                                      std::shared_ptr<int> lease = nullptr) {
        core::CompletionList list;
        for (std::string& label : labels) {
            core::CompletionItem item;
            item.insert_text = label;
            item.label = std::move(label);
            item.insert = item.replace = {{line, from}, {line, to}};
            list.items.push_back(std::move(item));
        }
        list.incomplete = incomplete;
        list.lease = std::move(lease);
        return list;
    }

    ui::SuggestWidget& list() {
        return *window_->suggest_widget();
    }
    void key(Qt::Key code, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QTest::keyClick(window_->view(), code, modifiers);
    }
    std::string text() {
        return window_->view()->document()->text().to_string();
    }
    std::vector<std::string> shown_labels(const std::vector<core::CompletionItem>& all) {
        std::vector<std::string> labels;
        for (const std::size_t position : list().shown()) {
            labels.push_back(all[position].label);
        }
        return labels;
    }
    // Settings of the window, for a test that needs some.
    void settings(const std::string& json) {
        settings_file_ = write("settings.json", json);
    }
};

} // namespace

TEST_F(CompletionWindowTest, ControlSpaceAsksTheProvidersAndOpensTheListWhenTheyAnswer) {
    open_document("foo.co");
    const auto provider = provide();

    key(Qt::Key_Space, Qt::ControlModifier);

    ASSERT_EQ(provider->asked.size(), 1u);
    EXPECT_EQ(provider->asked[0].first.position, (core::Position{0, 6}));
    EXPECT_EQ(provider->asked[0].first.version, window_->view()->document()->version());
    EXPECT_EQ(provider->asked[0].second.trigger, core::CompletionContext::Trigger::invoked);
    EXPECT_FALSE(list().is_open()) << "the list waits for the answer";

    provider->reply(0, items({"console", "constructor", "toString"}, 0, 4, 6));

    ASSERT_TRUE(list().is_open());
    EXPECT_EQ(list().shown().size(), 2u);
    EXPECT_EQ(window_->suggest_controller()->lists(), 1u);
}

TEST_F(CompletionWindowTest, NoSuggestionsAreSaidWhenTheUserAskedAndThereAreNone) {
    open_document("foo.co");
    const auto provider = provide();

    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, items({}, 0, 4, 6));

    EXPECT_FALSE(list().is_open());
    EXPECT_EQ(window_->status_bar().message(), "No suggestions.");
}

TEST_F(CompletionWindowTest, TypingAWordAsksAndTypingDoesNotWaitForTheAnswer) {
    open_document("");
    const auto provider = provide();

    type("c");
    ASSERT_EQ(provider->asked.size(), 1u);
    EXPECT_EQ(provider->asked[0].second.trigger, core::CompletionContext::Trigger::invoked);
    type("on");
    EXPECT_EQ(text(), "con") << "typing went on";
    EXPECT_EQ(provider->asked.size(), 1u) << "and did not ask again";
    EXPECT_FALSE(list().is_open());

    provider->reply(0, items({"console", "constructor", "toString"}, 0, 0, 1));

    // The list opens as it is filtered by what was typed meanwhile.
    ASSERT_TRUE(list().is_open());
    EXPECT_EQ(list().shown().size(), 2u);
    type("s");
    EXPECT_EQ(provider->asked.size(), 1u) << "the open list is filtered, not asked";
    EXPECT_EQ(list().shown().size(), 2u);
}

TEST_F(CompletionWindowTest, QuickSuggestionsAreOffWhereTheSettingsSayAndInStringsAndComments) {
    settings(R"j({"editor.quickSuggestions": {"other": "off", "comments": "on"},
                  "editor.wordBasedSuggestions": "off"})j");
    open_document("");
    const auto provider = provide();

    type("c");

    EXPECT_TRUE(provider->asked.empty()) << "code is off";
    key(Qt::Key_Backspace);

    // In a comment, which the settings turn on, it asks.
    class Comment final : public core::Highlighter {
    public:
        std::vector<core::HighlightSpan> spans(std::size_t line) const override {
            return line == 0 ? std::vector<core::HighlightSpan>{{0, 10, "comment.line"}}
                             : std::vector<core::HighlightSpan>{};
        }
        std::string_view root_scope() const override {
            return "source.test";
        }
        std::uint64_t version() const override {
            return 1;
        }
    };
    window_->view()->set_highlighter(std::make_shared<Comment>());
    type("c");
    EXPECT_EQ(provider->asked.size(), 1u);
}

TEST_F(CompletionWindowTest, AWordInAStringOrACommentAsksNothingByDefault) {
    open_document("");
    const auto provider = provide();
    class StringSpan final : public core::Highlighter {
    public:
        std::vector<core::HighlightSpan> spans(std::size_t line) const override {
            return line == 0 ? std::vector<core::HighlightSpan>{{0, 10, "string.quoted"}}
                             : std::vector<core::HighlightSpan>{};
        }
        std::string_view root_scope() const override {
            return "source.test";
        }
        std::uint64_t version() const override {
            return 1;
        }
    };
    window_->view()->set_highlighter(std::make_shared<StringSpan>());

    type("c");

    EXPECT_TRUE(provider->asked.empty());
}

TEST_F(CompletionWindowTest, OnlyTheStartOfAWordOrANumberFreeWordAsks) {
    open_document("abcdef");
    const auto provider = provide();

    // Not at the end of the word, and not just after its first character.
    window_->view()->select_range(core::Selection::caret(3));
    type("x");
    EXPECT_TRUE(provider->asked.empty()) << "in the middle of a word";

    window_->view()->select_range(
        core::Selection::caret(window_->view()->document()->text().size()));
    key(Qt::Key_Return);
    type("12");
    EXPECT_TRUE(provider->asked.empty()) << "a number";
    key(Qt::Key_Space);
    type("a");
    EXPECT_EQ(provider->asked.size(), 1u);
}

TEST_F(CompletionWindowTest, ATriggerCharacterAsksOnlyTheProvidersThatNameIt) {
    open_document("foo");
    const auto dotted = provide({"."});
    const auto colon = provide({":"});
    const auto none = provide();

    type(".");

    EXPECT_EQ(dotted->asked.size(), 1u);
    EXPECT_EQ(dotted->asked[0].second.trigger, core::CompletionContext::Trigger::trigger_character);
    EXPECT_EQ(dotted->asked[0].second.trigger_character, ".");
    EXPECT_TRUE(colon->asked.empty());
    EXPECT_TRUE(none->asked.empty());
}

TEST_F(CompletionWindowTest, TriggerCharactersAskNothingWhenTheSettingIsOff) {
    settings(R"j({"editor.suggestOnTriggerCharacters": false,
                  "editor.wordBasedSuggestions": "off"})j");
    open_document("foo");
    const auto dotted = provide({"."});

    type(".");

    EXPECT_TRUE(dotted->asked.empty());
}

TEST_F(CompletionWindowTest, WhatTheBestGroupGaveKeepsTheWorseGroupFromBeingAsked) {
    open_document("");
    const auto specific = provide({}, {{.language = "plaintext"}});
    const auto any = provide({}, {{.language = "*"}});

    key(Qt::Key_Space, Qt::ControlModifier);
    ASSERT_EQ(specific->asked.size(), 1u);
    EXPECT_TRUE(any->asked.empty());
    specific->reply(0, items({"a"}, 0, 0, 0));
    EXPECT_TRUE(any->asked.empty());
    EXPECT_TRUE(list().is_open());
}

TEST_F(CompletionWindowTest, AnAnswerForTextThatChangedBeforeTheCaretIsDroppedAndReleased) {
    open_document("");
    const auto provider = provide();
    const auto lease = std::make_shared<int>(0);

    type("c");
    key(Qt::Key_Backspace);
    type("d");
    provider->reply(0, items({"dog"}, 0, 0, 1, false, lease));

    EXPECT_FALSE(list().is_open());
    EXPECT_EQ(lease.use_count(), 1) << "what the answer held is released";
}

TEST_F(CompletionWindowTest, ARequestThatIsNoLongerWantedIsCancelledAndItsLateAnswerReleased) {
    open_document("foo.co");
    const auto provider = provide();
    const auto first = std::make_shared<int>(0);
    const auto second = std::make_shared<int>(0);

    key(Qt::Key_Space, Qt::ControlModifier);
    key(Qt::Key_Space, Qt::ControlModifier);

    EXPECT_EQ(provider->asked.size(), 2u);
    EXPECT_EQ(provider->cancels, 1);
    provider->reply(1, items({"console"}, 0, 4, 6, false, second));
    EXPECT_TRUE(list().is_open());
    EXPECT_EQ(second.use_count(), 2) << "the list holds the second answer";
    EXPECT_EQ(first.use_count(), 1);
}

TEST_F(CompletionWindowTest, EveryListIsReleasedWhenTheListOfSuggestionsClosesOneWayOrAnother) {
    open_document("foo.co");
    const auto provider = provide();
    const auto lease = std::make_shared<int>(0);

    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, items({"console", "constructor"}, 0, 4, 6, false, lease));
    EXPECT_EQ(lease.use_count(), 2);
    key(Qt::Key_Escape);
    EXPECT_FALSE(list().is_open());
    EXPECT_EQ(lease.use_count(), 1) << "Escape";

    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(1, items({"console", "constructor"}, 0, 4, 6, false, lease));
    key(Qt::Key_Return);
    EXPECT_EQ(lease.use_count(), 1) << "accepting";

    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(2, items({"console"}, 0, 4, 6, false, lease));
    type("z");
    EXPECT_FALSE(list().is_open());
    EXPECT_EQ(lease.use_count(), 1) << "typing what nothing matches";
}

TEST_F(CompletionWindowTest, AcceptingPutsTheTextOverTheTypedWordAtEveryCursorAsOneUndoStep) {
    open_document("a.co\nb.co\n");
    const auto provider = provide();
    const auto& content = window_->view()->document()->text();
    window_->view()->select_ranges({core::Selection::caret(content.offset_at({0, 4})),
                                    core::Selection::caret(content.offset_at({1, 4}))},
                                   0);

    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, items({"console"}, 0, 2, 4));
    ASSERT_TRUE(list().is_open());
    key(Qt::Key_Return);

    EXPECT_EQ(text(), "a.console\nb.console\n");
    EXPECT_EQ(window_->view()->document()->selections().all().size(), 2u);
    EXPECT_EQ(window_->view()->document()->selections().primary(),
              core::Selection::caret(window_->view()->document()->text().offset_at({0, 9})));
    window_->commands().execute("undo");
    EXPECT_EQ(text(), "a.co\nb.co\n");
}

TEST_F(CompletionWindowTest, TheTextGoesOverWhatWasTypedSinceTheAnswerAndWhatTheRangeCovers) {
    open_document("");
    const auto provider = provide();
    type("c");
    core::CompletionList list_of = items({"console"}, 0, 0, 1);
    list_of.items[0].insert = {{0, 0}, {0, 1}};
    list_of.items[0].replace = {{0, 0}, {0, 3}};
    provider->reply(0, std::move(list_of));
    type("o");
    ASSERT_TRUE(list().is_open());

    key(Qt::Key_Tab);

    EXPECT_EQ(text(), "console");
}

TEST_F(CompletionWindowTest, ASnippetIsPutInWrittenOutWithItsFirstTabStopSelected) {
    open_document("foo.co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    core::CompletionList snippets = items({"for"}, 0, 4, 6);
    snippets.items[0].insert_text = "log(${1:value}, $2)$0";
    snippets.items[0].label = "co-log";
    snippets.items[0].snippet = true;
    provider->reply(0, std::move(snippets));
    ASSERT_TRUE(list().is_open());

    key(Qt::Key_Return);

    EXPECT_EQ(text(), "foo.log(value, )");
    EXPECT_EQ(text().find('$'), std::string::npos);
    EXPECT_EQ(window_->view()->document()->selections().primary(), (core::Selection{8, 13}));
}

namespace {

// A snippet completion for the word "co" that ends at `column` of the first line.
core::CompletionList snippet_list(const std::string& snippet, std::size_t column) {
    core::CompletionItem item;
    item.label = "co-snippet";
    item.insert_text = snippet;
    item.snippet = true;
    item.insert = item.replace = {{0, column - 2}, {0, column}};
    core::CompletionList list;
    list.items.push_back(std::move(item));
    return list;
}

} // namespace

TEST_F(CompletionWindowTest, SnippetChoicesKeepTheirOrderAndExcludeOtherProviders) {
    settings(R"({"editor.wordBasedSuggestions":"allDocuments"})");
    open_document("co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, snippet_list("${1|zebra,apple,one|} $2", 2));
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    key(Qt::Key_Return);

    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    EXPECT_EQ(list().shown_labels(), (std::vector<std::string>{"zebra", "apple", "one"}));
    EXPECT_EQ(provider->asked.size(), 1u);
    EXPECT_EQ(window_->suggest_controller()->lists(), 0u);
    EXPECT_EQ(window_->view()->document()->selections().primary(), (core::Selection{0, 5}));
    const QRect anchor = window_->view()->cursor_rect(0);
    EXPECT_EQ(list().geometry().top(),
              window_->view()->viewport()->mapTo(window_.get(), anchor.bottomLeft()).y() + 1);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/snippet_choices.png");
    }
}

TEST_F(CompletionWindowTest, AcceptingASnippetChoiceReplacesMirrorsAndAdvances) {
    open_document("co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, snippet_list("(${1|one,two,three|}, $1, ${2:next})$0", 2));
    key(Qt::Key_Return);
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));

    key(Qt::Key_Down);
    key(Qt::Key_Tab);

    EXPECT_EQ(text(), "(two, two, next)");
    EXPECT_EQ(window_->view()->document()->selections().primary(), (core::Selection{11, 15}));
    EXPECT_TRUE(window_->view()->in_snippet());
    EXPECT_FALSE(list().is_open());
    key(Qt::Key_Tab);
    EXPECT_FALSE(window_->view()->in_snippet());
}

TEST_F(CompletionWindowTest, SnippetChoicesReplaceEveryCursorsPlaceholder) {
    open_document("co\nco");
    window_->view()->select_ranges({core::Selection::caret(2), core::Selection::caret(5)}, 0);
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, snippet_list("${1|é,長い|}-$1-$2", 2));
    key(Qt::Key_Return);
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));

    key(Qt::Key_Down);
    key(Qt::Key_Return);

    EXPECT_EQ(text(), "長い-長い-\n長い-長い-");
    EXPECT_EQ(window_->view()->document()->selections().all().size(), 2u);
    EXPECT_TRUE(window_->view()->in_snippet());
}

TEST_F(CompletionWindowTest, EscapeClosesSnippetChoicesAndKeepsTheSession) {
    open_document("");
    window_->view()->complete({.text = "${1|one,two|} ${2:next}", .snippet = true});
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));

    key(Qt::Key_Escape);
    QApplication::processEvents();

    EXPECT_FALSE(list().is_open());
    EXPECT_TRUE(window_->view()->in_snippet());
    EXPECT_EQ(text(), "one next");
    key(Qt::Key_Tab);
    EXPECT_EQ(window_->view()->document()->selections().primary(), (core::Selection{4, 8}));
    key(Qt::Key_Backtab, Qt::ShiftModifier);
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    EXPECT_EQ(list().shown_labels(), (std::vector<std::string>{"one", "two"}));
}

TEST_F(CompletionWindowTest, MovingToAnotherTabStopClosesTheChoiceList) {
    open_document("");
    window_->view()->complete({.text = "${1|one,two|} ${2:next}", .snippet = true});
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));

    window_->view()->select_range({4, 8});

    EXPECT_TRUE(window_->view()->in_snippet());
    EXPECT_FALSE(list().is_open());
}

TEST_F(CompletionWindowTest, LeavingASnippetClosesItsChoicesWithoutMovingTheSelection) {
    open_document("");
    window_->view()->complete({.text = "${1|one,two|}$0", .snippet = true});
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    const auto selection = window_->view()->document()->selections().primary();

    window_->commands().execute("leaveSnippet");

    EXPECT_EQ(window_->view()->document()->selections().primary(), selection);
    EXPECT_FALSE(window_->view()->in_snippet());
    EXPECT_FALSE(list().is_open());
}

TEST_F(CompletionWindowTest, ShiftTabLeavesTheChoiceListForThePreviousTabStop) {
    open_document("");
    window_->view()->complete({.text = "${1:first} ${2|one,two|} $0", .snippet = true});
    key(Qt::Key_Tab);
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));

    key(Qt::Key_Backtab, Qt::ShiftModifier);
    ASSERT_TRUE(wait_until([&] { return !list().is_open(); }));

    EXPECT_EQ(window_->view()->document()->selections().primary(), (core::Selection{0, 5}));
    EXPECT_TRUE(window_->view()->in_snippet());
}

TEST_F(CompletionWindowTest, AcceptingAChoiceOpensTheNextChoiceList) {
    open_document("");
    window_->view()->complete({.text = "${1|one,two|} ${2|red,blue|}$0", .snippet = true});
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    key(Qt::Key_Down);
    key(Qt::Key_Return);
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));

    EXPECT_EQ(list().shown_labels(), (std::vector<std::string>{"red", "blue"}));
    key(Qt::Key_Down);
    key(Qt::Key_Return);
    EXPECT_EQ(text(), "two blue");
    EXPECT_FALSE(window_->view()->in_snippet());
}

TEST_F(CompletionWindowTest, SnippetChoiceContextAppliesWhileTheListIsOpen) {
    keybindings_file_ = write("keybindings.json", R"([
        {"key":"ctrl+alt+q","command":"jumpToNextSnippetPlaceholder","when":"inSnippetChoice"}
    ])");
    open_document("");
    window_->view()->complete({.text = "${1|one,two|} ${2:next}", .snippet = true});
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));

    key(Qt::Key_Q, Qt::ControlModifier | Qt::AltModifier);
    ASSERT_TRUE(wait_until([&] { return !list().is_open(); }));
    EXPECT_EQ(window_->view()->document()->selections().primary(), (core::Selection{4, 8}));
}

TEST_F(CompletionWindowTest, TypingInAChoiceKeepsOptionsAndReplacesTheWholePlaceholder) {
    open_document("");
    const auto provider = provide({"."});
    window_->view()->complete({.text = "${1|one,two|} $1 ${2:next}", .snippet = true});
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));

    type(".");
    EXPECT_TRUE(list().is_open());
    EXPECT_EQ(list().shown_labels(), (std::vector<std::string>{"one", "two"}));
    EXPECT_TRUE(provider->asked.empty());
    key(Qt::Key_Down);
    key(Qt::Key_Return);
    EXPECT_EQ(text(), "two two next");
    EXPECT_EQ(window_->view()->document()->selections().primary(), (core::Selection{8, 12}));
}

TEST_F(CompletionWindowTest, PendingCompletionsDoNotReplaceSnippetChoices) {
    open_document("co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    ASSERT_EQ(provider->asked.size(), 1u);
    const auto late_reply = provider->pending[0];
    window_->view()->complete({.text = "${1|one,two|} $0", .snippet = true});
    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));

    EXPECT_EQ(provider->cancels, 1);
    late_reply(items({"coffee"}, 0, 0, 2));
    EXPECT_EQ(list().shown_labels(), (std::vector<std::string>{"one", "two"}));
}

TEST_F(CompletionWindowTest, SnippetVariablesUseTheDocumentWorkspaceLanguageAndClipboard) {
    workspace_ = *core::Workspace::open(scratch_);
    open_document("co");
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("example.cpp", "co").string())));
    window_->view()->select_range(core::Selection::caret(2));
    window_->view()->setFocus();
    QApplication::processEvents();
    const QString previous_clipboard = QApplication::clipboard()->text();
    QApplication::clipboard()->setText("clipboard value");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    ASSERT_EQ(provider->pending.size(), 1u);
    provider->reply(
        0,
        snippet_list(
            "$TM_FILENAME|$RELATIVE_FILEPATH|$WORKSPACE_NAME|$WORKSPACE_FOLDER|$LINE_COMMENT|$"
            "BLOCK_COMMENT_START|$BLOCK_COMMENT_END|${TM_SELECTED_TEXT:empty}|$CLIPBOARD|${1:stop}",
            2));
    ASSERT_TRUE(list().is_open());
    key(Qt::Key_Return);
    QApplication::clipboard()->setText(previous_clipboard);

    const std::string expected = "example.cpp|example.cpp|" + workspace_->name + "|" +
                                 workspace_->folder.string() +
                                 "|//|/*|*/|empty|clipboard value|stop";
    EXPECT_EQ(text(), expected);
    EXPECT_EQ(window_->view()->document()->selections().primary().start(), expected.size() - 4);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/snippet_variables.png");
    }
    key(Qt::Key_Z, Qt::ControlModifier);
    EXPECT_EQ(text(), "co");
}

TEST_F(CompletionWindowTest, SelectionVariablesPreserveLiteralTextAtTheInsertion) {
    open_document("selected $1");
    window_->view()->select_range({0, 11});
    core::Completion item;
    item.snippet = true;
    item.text = "[$TM_SELECTED_TEXT]${1:stop}";
    window_->view()->complete(item);
    EXPECT_EQ(text(), "[selected $1]stop");
    EXPECT_EQ(window_->view()->document()->selections().primary(), (core::Selection{13, 17}));
}

TEST_F(CompletionWindowTest, FullMultiCursorPasteKeepsTheWholeClipboardInEachSnippet) {
    settings_file_ =
        write("settings.json",
              R"({"editor.wordBasedSuggestions":"off","editor.multiCursorPaste":"full"})");
    open_document("co\nco");
    window_->view()->select_ranges({core::Selection::caret(2), core::Selection::caret(5)}, 0);
    const QString previous_clipboard = QApplication::clipboard()->text();
    QApplication::clipboard()->setText("one\ntwo");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    ASSERT_EQ(provider->pending.size(), 1u);
    provider->reply(0, snippet_list("$CLIPBOARD", 2));
    key(Qt::Key_Return);
    QApplication::clipboard()->setText(previous_clipboard);
    EXPECT_EQ(text(), "one\ntwo\none\ntwo");
}

TEST_F(CompletionWindowTest, TabMovesThroughTheTabStopsOfASnippetAndShiftTabBack) {
    open_document("co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, snippet_list("log(${1:value}, ${2:other})$0;", 2));
    key(Qt::Key_Return);
    const auto selected = [this] { return window_->view()->document()->selections().primary(); };
    ASSERT_EQ(selected(), (core::Selection{4, 9}));

    key(Qt::Key_Tab);
    EXPECT_EQ(selected(), (core::Selection{11, 16}));
    EXPECT_EQ(text(), "log(value, other);");
    key(Qt::Key_Backtab, Qt::ShiftModifier);
    EXPECT_EQ(selected(), (core::Selection{4, 9}));
    key(Qt::Key_Tab);
    key(Qt::Key_Tab);
    EXPECT_EQ(selected(), core::Selection::caret(17));
    EXPECT_EQ(QApplication::focusWidget(), window_->view());

    key(Qt::Key_Tab);
    EXPECT_EQ(text(), "log(value, other)   ;") << "Tab indents after the last tab stop";
}

TEST_F(CompletionWindowTest, EscapeLeavesTheSnippetAndTabIndentsAgain) {
    open_document("co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, snippet_list("${1:a}\n${1:a} $2", 2));
    key(Qt::Key_Return);
    ASSERT_EQ(window_->view()->document()->selections().all().size(), 2u);

    key(Qt::Key_Escape);
    EXPECT_EQ(window_->view()->document()->selections().all().size(), 1u);
    EXPECT_EQ(window_->view()->document()->selections().primary(), (core::Selection{0, 1}));
    key(Qt::Key_Tab);
    EXPECT_EQ(text(), "    a\na ") << "Tab indents the selected line";
}

TEST_F(CompletionWindowTest, TabAcceptsASuggestionThatShowsInASnippet) {
    open_document("co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, snippet_list("(${1:x}, ${2:y})", 2));
    key(Qt::Key_Return);
    ASSERT_EQ(window_->view()->document()->selections().primary(), (core::Selection{1, 2}));

    type("x");
    ASSERT_EQ(provider->asked.size(), 2u);
    provider->reply(1, items({"xylophone"}, 0, 1, 2));
    ASSERT_TRUE(list().is_open());
    key(Qt::Key_Tab);

    EXPECT_EQ(text(), "(xylophone, y)");
    EXPECT_EQ(window_->view()->document()->selections().primary(), core::Selection::caret(10));
    key(Qt::Key_Tab);
    EXPECT_EQ(window_->view()->document()->selections().primary(), (core::Selection{12, 13}))
        << "the snippet goes on after the suggestion";
}

TEST_F(CompletionWindowTest, AcceptingANestedSnippetKeepsTheOuterTabStops) {
    open_document("co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, snippet_list("(${1:x}, ${2:y})$0", 2));
    key(Qt::Key_Return);

    type("co");
    ASSERT_EQ(provider->asked.size(), 2u);
    auto nested = items({"co-nested"}, 0, 1, 2);
    nested.items[0].insert_text = "[${1:a}, ${2:b}]$0";
    nested.items[0].snippet = true;
    provider->reply(1, std::move(nested));
    ASSERT_TRUE(list().is_open());
    key(Qt::Key_Tab);

    const auto selected = [this] { return window_->view()->document()->selections().primary(); };
    EXPECT_EQ(text(), "([a, b], y)");
    EXPECT_EQ(selected(), (core::Selection{2, 3}));
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/nested_snippet.png");
    }
    key(Qt::Key_Tab);
    EXPECT_EQ(selected(), (core::Selection{5, 6}));
    key(Qt::Key_Backtab, Qt::ShiftModifier);
    EXPECT_EQ(selected(), (core::Selection{2, 3}));
    key(Qt::Key_Tab);
    key(Qt::Key_Tab);
    EXPECT_EQ(selected(), core::Selection::caret(7));
    EXPECT_TRUE(window_->view()->in_snippet());
    key(Qt::Key_Tab);
    EXPECT_EQ(selected(), (core::Selection{9, 10}));
    key(Qt::Key_Tab);
    EXPECT_EQ(selected(), core::Selection::caret(11));
    EXPECT_FALSE(window_->view()->in_snippet());
    EXPECT_EQ(QApplication::focusWidget(), window_->view());
}

TEST_F(CompletionWindowTest, TheTabStopsOfASnippetAreMarkedWhileItLasts) {
    open_document("co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, snippet_list("a(${1:one}, ${2:two})\n$0\n", 2));
    key(Qt::Key_Return);

    // The second line below the snippet shows the plain background of a line without the caret.
    const auto pixel = [this](std::size_t offset) {
        const QRect at = window_->view()->cursor_rect(offset);
        return window_->view()->viewport()->grab().toImage().pixelColor(at.left() + 4,
                                                                        at.top() + 1);
    };
    const std::size_t second = text().find("two");
    const std::size_t empty_line = text().size();
    const QColor plain = pixel(empty_line);
    EXPECT_NE(pixel(second), plain);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        window_->grab().save(QString::fromUtf8(directory) + "/snippet_tab_stops.png");
    }

    key(Qt::Key_Escape);
    EXPECT_EQ(pixel(second), plain);
}

TEST_F(CompletionWindowTest, TheMarksGoWhenSomethingElseMovesTheSelectionsOutOfTheSnippet) {
    open_document("co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, snippet_list("a(${1:one}, ${2:two})\n$0\n", 2));
    key(Qt::Key_Return);
    const auto pixel = [this](std::size_t offset) {
        const QRect at = window_->view()->cursor_rect(offset);
        return window_->view()->viewport()->grab().toImage().pixelColor(at.left() + 4,
                                                                        at.top() + 1);
    };
    const std::size_t second = text().find("two");
    const QColor marked = pixel(second);

    ASSERT_TRUE(window_->view()->document()->set_selections(
        core::SelectionSet::from({core::Selection::caret(text().size())})));
    window_->view()->document_changed_elsewhere();

    EXPECT_NE(pixel(second), marked);
}

TEST_F(CompletionWindowTest, TheLinesOfASnippetAreIndentedWithTabsWhereTheDocumentIs) {
    settings(R"j({"editor.wordBasedSuggestions": "off", "editor.insertSpaces": false,
                  "editor.detectIndentation": false})j");
    open_document("co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, snippet_list("{\n    $0\n}", 2));

    key(Qt::Key_Return);

    EXPECT_EQ(text(), "{\n\t\n}");
}

TEST_F(CompletionWindowTest, TheLinesOfATextTakeTheIndentationOfTheLineUnlessItKeepsItsOwn) {
    open_document("  foo.co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    core::CompletionList lines = items({"console"}, 0, 6, 8);
    lines.items[0].insert_text = "one\n  two";
    provider->reply(0, std::move(lines));

    key(Qt::Key_Return);

    EXPECT_EQ(text(), "  foo.one\n    two");
}

TEST_F(CompletionWindowTest, AnIncompleteListIsAskedForAgainAsTheUserTypesAndOnlyThatOne) {
    open_document("foo.c");
    const auto incomplete = provide();
    const auto complete = provide();
    const auto first = std::make_shared<int>(0);
    const auto second = std::make_shared<int>(0);

    key(Qt::Key_Space, Qt::ControlModifier);
    incomplete->reply(0, items({"console", "cat"}, 0, 4, 5, true, first));
    complete->reply(0, items({"constant"}, 0, 4, 5));
    ASSERT_TRUE(list().is_open());
    EXPECT_EQ(list().shown().size(), 3u);

    type("o");

    ASSERT_EQ(incomplete->asked.size(), 2u);
    EXPECT_EQ(incomplete->asked[1].second.trigger, core::CompletionContext::Trigger::incomplete);
    EXPECT_EQ(incomplete->asked[1].first.position, (core::Position{0, 6}));
    EXPECT_EQ(complete->asked.size(), 1u) << "a complete list is not asked again";

    incomplete->reply(1, items({"console", "color"}, 0, 4, 6, false, second));

    EXPECT_EQ(list().shown().size(), 3u);
    EXPECT_EQ(first.use_count(), 1) << "the list that was replaced is released";
    EXPECT_EQ(second.use_count(), 2);
    type("l");
    EXPECT_EQ(incomplete->asked.size(), 2u) << "the new list is complete";
}

TEST_F(CompletionWindowTest, AnIncompleteListIsNotAskedAgainWhenTheCaretDoesNotMoveOn) {
    open_document("foo.co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, items({"console", "color"}, 0, 4, 6, true));
    ASSERT_TRUE(list().is_open());

    key(Qt::Key_Backspace);

    EXPECT_EQ(provider->asked.size(), 1u);
}

TEST_F(CompletionWindowTest, AnItemThatReplacesTheWordPastTheCaretTakesItsRestToo) {
    open_document("foo.col");
    const auto provider = provide();
    window_->view()->select_range(core::Selection::caret(5));
    key(Qt::Key_Space, Qt::ControlModifier);
    provider->reply(0, items({"console"}, 0, 4, 7));
    ASSERT_TRUE(list().is_open());

    key(Qt::Key_Return);

    EXPECT_EQ(text(), "foo.console");
}

TEST_F(CompletionWindowTest, AnItemThatKeepsItsWhitespaceIsNotIndentedLikeTheLine) {
    open_document("  foo.co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    core::CompletionList lines = items({"console"}, 0, 6, 8);
    lines.items[0].insert_text = "one\ntwo";
    lines.items[0].keep_whitespace = true;
    provider->reply(0, std::move(lines));

    key(Qt::Key_Return);

    EXPECT_EQ(text(), "  foo.one\ntwo");
}

TEST_F(CompletionWindowTest, AnIncompleteListThatGivesNothingNowIsGone) {
    open_document("foo.c");
    const auto incomplete = provide();
    const auto complete = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    incomplete->reply(0, items({"console"}, 0, 4, 5, true));
    complete->reply(0, items({"constant"}, 0, 4, 5));
    type("o");

    incomplete->reply(1, items({}, 0, 4, 6));

    ASSERT_TRUE(list().is_open());
    EXPECT_EQ(list().shown().size(), 1u);
}

TEST_F(CompletionWindowTest, AnItemWhoseRangeIsNotOnTheLineOfTheCaretIsLeftOut) {
    open_document("a\nfoo.co");
    const auto provider = provide();
    key(Qt::Key_Space, Qt::ControlModifier);
    core::CompletionList list_of = items({"console", "color", "constant"}, 1, 4, 6);
    list_of.items[1].insert = list_of.items[1].replace = {{0, 4}, {0, 6}};
    list_of.items[2].replace = {{1, 3}, {1, 6}};

    provider->reply(0, std::move(list_of));

    ASSERT_TRUE(list().is_open());
    EXPECT_EQ(list().shown().size(), 1u);
}

TEST_F(CompletionWindowTest, AProviderThatFailsGivesNoSuggestions) {
    open_document("foo.co");
    const auto provider = provide();

    key(Qt::Key_Space, Qt::ControlModifier);
    provider->fail(0);

    EXPECT_FALSE(list().is_open());
    EXPECT_EQ(window_->suggest_controller()->lists(), 0u);
}

TEST_F(CompletionWindowTest, TheProvidersOfExtensionsAreInTheRegistryAndLeaveWithTheirHandles) {
    extension_dirs_ = {ANVIL_COMPLETIONS_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    const std::size_t words_only = 1;
    ASSERT_TRUE(
        wait_until([&] { return window_->completion_providers().size() == words_only + 1; }));

    window_->bridge().host()->language_features().clear();

    EXPECT_EQ(window_->completion_providers().size(), words_only)
        << "the provider of the words stays";
}

TEST_F(CompletionWindowTest, TheItemsOfAnExtensionsProviderComeThroughTheExtensionHost) {
    extension_dirs_ = {ANVIL_COMPLETIONS_EXTENSION};
    settings("{\"editor.wordBasedSuggestions\": \"off\"}");
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(
        window_->open_file(QString::fromStdString(write("a.txt", "items \nmore\n").string())));
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    window_->view()->select_range(core::Selection::caret(6));
    ASSERT_TRUE(wait_until([&] { return window_->completion_providers().size() == 2; }));

    key(Qt::Key_Space, Qt::ControlModifier);

    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    EXPECT_EQ(list().shown().size(), 4u);
    type("co");
    EXPECT_EQ(list().shown().size(), 1u);
    key(Qt::Key_Return);
    EXPECT_EQ(window_->view()->document()->text().line(0), "items console");
    EXPECT_FALSE(list().is_open());
}

namespace {

// The words of the open documents in the list of suggestions.
class WordSuggestionsTest : public CompletionWindowTest {
protected:
    // The labels of the rows of the list, in the order shown.
    std::vector<std::string> rows() {
        std::vector<std::string> labels = list().shown_labels();
        std::ranges::sort(labels);
        return labels;
    }
    // Opens `others` and then the document `edited`, whose caret is put at the end.
    void open_documents(const std::vector<std::pair<std::string, std::string>>& others,
                        const std::string& edited_name, const std::string& edited_text) {
        for (const auto& [name, content] : others) {
            ASSERT_TRUE(window_->open_file(QString::fromStdString(write(name, content).string())));
        }
        ASSERT_TRUE(
            window_->open_file(QString::fromStdString(write(edited_name, edited_text).string())));
        window_->view()->setFocus();
        window_->view()->select_range(
            core::Selection::caret(window_->view()->document()->text().size()));
        QApplication::processEvents();
    }
    void open_window(const std::string& setting) {
        settings("{\"editor.wordBasedSuggestions\": \"" + setting + "\"}");
        create_window();
        window_->workbench()->set_visible(Part::sidebar, true);
        window_->workbench()->set_visible(Part::panel, true);
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    }
    std::vector<std::string> words_for(const std::string& setting) {
        open_window(setting);
        open_documents({{"b.txt", "bravo\n"}, {"c.md", "charlie\n"}}, "a.txt", "alpha\n");
        key(Qt::Key_Space, Qt::ControlModifier);
        if (!wait_until([&] { return list().is_open(); })) {
            return {};
        }
        return rows();
    }
};

} // namespace

TEST_F(WordSuggestionsTest, ControlSpaceOffersTheWordsOfTheDocumentAndEnterInsertsOne) {
    settings("{}");
    open_document("alpha beta alphabet\nal");

    key(Qt::Key_Space, Qt::ControlModifier);

    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    EXPECT_EQ(rows(), (std::vector<std::string>{"alpha", "alphabet"}));
    key(Qt::Key_Return);
    EXPECT_EQ(window_->view()->document()->text().line(1).substr(0, 5), "alpha");
    EXPECT_FALSE(list().is_open());
}

TEST_F(WordSuggestionsTest, TypingTheStartOfAWordOpensTheList) {
    settings("{}");
    open_document("alpha beta\n");

    type("be");

    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    EXPECT_EQ(rows(), (std::vector<std::string>{"beta"}));
}

TEST_F(WordSuggestionsTest, TheWordsOfTheOpenDocumentsOfTheLanguageAreTheDefault) {
    EXPECT_EQ(words_for("offWithInlineSuggestions"), (std::vector<std::string>{"alpha", "bravo"}));
}

TEST_F(WordSuggestionsTest, MatchingDocumentsOfferTheWordsOfThoseOfTheLanguage) {
    EXPECT_EQ(words_for("matchingDocuments"), (std::vector<std::string>{"alpha", "bravo"}));
}

TEST_F(WordSuggestionsTest, TheCurrentDocumentOffersItsOwnWordsOnly) {
    EXPECT_EQ(words_for("currentDocument"), (std::vector<std::string>{"alpha"}));
}

TEST_F(WordSuggestionsTest, AllDocumentsOfferTheWordsOfEveryOne) {
    EXPECT_EQ(words_for("allDocuments"), (std::vector<std::string>{"alpha", "bravo", "charlie"}));
}

TEST_F(WordSuggestionsTest, TurnedOffTheListOffersNoWords) {
    open_window("off");
    open_documents({{"b.txt", "bravo\n"}}, "a.txt", "alpha\nal");

    key(Qt::Key_Space, Qt::ControlModifier);

    QTest::qWait(150);
    EXPECT_FALSE(list().is_open());
}

TEST_F(WordSuggestionsTest, AProviderOfABetterSelectorThatGivesItemsHidesTheWords) {
    open_window("matchingDocuments");
    open_documents({}, "a.txt", "alpha beta\nal");
    const auto better = provide({}, {{.language = "plaintext"}});

    key(Qt::Key_Space, Qt::ControlModifier);
    ASSERT_EQ(better->asked.size(), 1u);
    better->reply(0, items({"almost"}, 1, 0, 2));

    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    QTest::qWait(100);
    EXPECT_EQ(rows(), (std::vector<std::string>{"almost"}));
}

TEST_F(WordSuggestionsTest, TheWordsShowWhenTheBetterProviderGivesNothing) {
    open_window("matchingDocuments");
    open_documents({}, "a.txt", "alpha beta\nal");
    const auto better = provide({}, {{.language = "plaintext"}});

    key(Qt::Key_Space, Qt::ControlModifier);
    better->reply(0, items({}, 1, 0, 2));

    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    EXPECT_EQ(rows(), (std::vector<std::string>{"alpha"}));
}

TEST_F(WordSuggestionsTest, AProviderOfAnEqualScoreIsAskedWithTheWordsAndTheListHasBoth) {
    open_window("matchingDocuments");
    open_documents({}, "a.txt", "alpha beta\nal");
    const auto equal = provide();

    key(Qt::Key_Space, Qt::ControlModifier);
    ASSERT_EQ(equal->asked.size(), 1u);
    equal->reply(0, items({"almost"}, 1, 0, 2));

    ASSERT_TRUE(wait_until([&] { return list().is_open(); }));
    EXPECT_EQ(rows(), (std::vector<std::string>{"almost", "alpha"}));
}

TEST_F(WordSuggestionsTest, AnEditWhileTheWordsAreFoundDropsTheAnswer) {
    open_window("matchingDocuments");
    open_documents({}, "a.txt", "alpha beta\nal");

    key(Qt::Key_Space, Qt::ControlModifier);
    type("x");
    QTest::qWait(150);

    EXPECT_EQ(window_->view()->document()->text().line(1), "alx");
    EXPECT_FALSE(list().is_open());
}

namespace {

// A hover provider that answers when the test says so, and notes what it was asked.
class FakeHovers final : public core::HoverProvider {
public:
    // An answer that never came holds the search, which holds the provider.
    ~FakeHovers() override {
        pending.clear();
    }

    core::RequestHandle provide_hover(const core::DocumentPosition& at,
                                      core::RequestCallback<core::Hover> done) override {
        asked.push_back(at);
        const std::size_t index = pending.size();
        pending.push_back(std::move(done));
        return core::RequestHandle([this, index] {
            ++cancels;
            if (pending[index]) {
                std::exchange(pending[index],
                              nullptr)(std::unexpected(core::RequestError::cancelled()));
            }
        });
    }

    void reply(std::size_t index, core::Hover hover) {
        ASSERT_TRUE(pending[index]);
        std::exchange(pending[index], nullptr)(std::move(hover));
    }
    void fail(std::size_t index, std::string message = "it broke") {
        ASSERT_TRUE(pending[index]);
        std::exchange(pending[index],
                      nullptr)(std::unexpected(core::RequestError::failed(std::move(message))));
    }

    std::vector<core::DocumentPosition> asked;
    std::vector<core::RequestCallback<core::Hover>> pending;
    int cancels = 0;
};

class HoverWindowTest : public FollowLinkTest {
protected:
    static constexpr const char* quick = R"j({"editor.hover.delay": 10})j";

    // A window with the sidebar and the panel open and the document shown, whose settings are
    // `settings_json`.
    void open_document(const std::string& text, const std::string& settings_json = quick) {
        settings_file_ = write("settings.json", settings_json);
        create_window();
        window_->workbench()->set_visible(Part::sidebar, true);
        window_->workbench()->set_visible(Part::panel, true);
        ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", text).string())));
        window_->activateWindow();
        ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
        window_->view()->setFocus();
        window_->view()->select_range(core::Selection::caret(0));
        QApplication::processEvents();
    }

    std::shared_ptr<FakeHovers> provide(core::LanguageSelector selector = {{.language = "*"}}) {
        const auto provider = std::make_shared<FakeHovers>();
        window_->hover_providers().add(std::move(selector), provider);
        return provider;
    }

    static core::Hover said(std::string markdown, std::optional<core::Range> range = std::nullopt,
                            std::shared_ptr<int> lease = nullptr) {
        return {.contents = {std::move(markdown)}, .range = range, .lease = std::move(lease)};
    }

    ui::HoverWidget& hover() {
        return *window_->hover_widget();
    }

    void send_to_view(QEvent::Type type, std::size_t offset, Qt::KeyboardModifiers modifiers) {
        ui::EditorView* editor = window_->view();
        const QRect rect = editor->cursor_rect(offset);
        const QPoint point(rect.left() + editor->fontMetrics().averageCharWidth() / 2,
                           rect.center().y());
        QMouseEvent event(type, QPointF(point), editor->viewport()->mapToGlobal(QPointF(point)),
                          type == QEvent::MouseMove ? Qt::NoButton : Qt::LeftButton,
                          type == QEvent::MouseButtonPress ? Qt::LeftButton : Qt::NoButton,
                          modifiers);
        QApplication::sendEvent(editor->viewport(), &event);
    }
    // The pointer moves over the character at `offset` of the document.
    void point_at(std::size_t offset, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        send_to_view(QEvent::MouseMove, offset, modifiers);
    }
    void click_at(std::size_t offset) {
        send_to_view(QEvent::MouseButtonPress, offset, Qt::NoModifier);
        send_to_view(QEvent::MouseButtonRelease, offset, Qt::NoModifier);
    }
    void leave_view() {
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(window_->view()->viewport(), &leave);
    }
    void enter_hover() {
        QEnterEvent enter(QPointF(5, 5), QPointF(5, 5), QPointF(5, 5));
        QApplication::sendEvent(&hover(), &enter);
    }
    void leave_hover() {
        QEvent leave(QEvent::Leave);
        QApplication::sendEvent(&hover(), &leave);
    }

    // Rests the pointer at `offset` and answers the first provider's request with `hover`.
    void show_hover(const std::shared_ptr<FakeHovers>& provider, std::size_t offset,
                    core::Hover answer) {
        const std::size_t before = provider->asked.size();
        point_at(offset);
        ASSERT_TRUE(wait_until([&] { return provider->asked.size() > before; }));
        provider->reply(before, std::move(answer));
    }

    static void wait_ms(int milliseconds) {
        QTest::qWait(milliseconds);
    }

    // The anchors of the hover: their text and address.
    std::vector<std::pair<QString, QString>> links() {
        std::vector<std::pair<QString, QString>> found;
        for (QTextBlock block = hover().browser()->document()->begin(); block.isValid();
             block = block.next()) {
            for (auto it = block.begin(); !it.atEnd(); ++it) {
                if (it.fragment().charFormat().isAnchor()) {
                    found.emplace_back(it.fragment().text(),
                                       it.fragment().charFormat().anchorHref());
                }
            }
        }
        return found;
    }

    void key(Qt::Key code, Qt::KeyboardModifiers modifiers = Qt::NoModifier) {
        QTest::keyClick(window_->view(), code, modifiers);
    }

    // Marks the diagnostics in the text of the shown document, as the window does for those that
    // sources report.
    void mark(const std::vector<core::Diagnostic>& diagnostics) {
        const core::Uri uri = core::Uri::file("/hover-marks");
        core::DiagnosticStore store;
        store.report("test", "owner", {{uri, diagnostics}});
        auto marks = std::make_shared<core::DiagnosticMarks>();
        marks->update(store.groups(uri), window_->view()->document()->text());
        window_->view()->set_diagnostic_marks(std::move(marks));
    }
};

} // namespace

TEST_F(HoverWindowTest, ThePointerRestingOnTextAsksTheProvidersAndShowsTheMarkdownWhenTheyAnswer) {
    open_document("alpha beta\ngamma\n");
    const auto provider = provide();

    point_at(7);
    EXPECT_TRUE(provider->asked.empty()) << "the pointer has to rest first";
    ASSERT_TRUE(wait_until([&] { return provider->asked.size() == 1; }));

    EXPECT_EQ(provider->asked[0].position, (core::Position{0, 7}));
    EXPECT_EQ(provider->asked[0].version, window_->view()->document()->version());
    EXPECT_FALSE(hover().isVisible()) << "the hover waits for the answer";

    provider->reply(0, said("**bold** and `code`", core::Range{{0, 6}, {0, 10}}));

    ASSERT_TRUE(hover().isVisible());
    EXPECT_EQ(hover().plain_text().trimmed(), "bold and code");
    EXPECT_EQ(hover().range(), (std::pair<std::size_t, std::size_t>(6, 10)));
    EXPECT_TRUE(window_->view()->hasFocus()) << "the mouse does not take the focus";
}

TEST_F(HoverWindowTest, TheHoverAppearsOnlyAfterTheDelaySetting) {
    open_document("alpha beta\n", R"j({"editor.hover.delay": 400})j");
    const auto provider = provide();

    point_at(7);
    wait_ms(150);
    EXPECT_TRUE(provider->asked.empty());

    EXPECT_TRUE(wait_until([&] { return provider->asked.size() == 1; }));
}

TEST_F(HoverWindowTest, WithoutASourceThereIsNoPopup) {
    open_document("alpha beta\n");

    point_at(7);
    wait_ms(100);
    EXPECT_FALSE(hover().isVisible());

    const auto provider = provide({{.language = "never"}});
    point_at(8);
    wait_ms(100);
    EXPECT_TRUE(provider->asked.empty()) << "its selector does not match the document";
    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, ProvidersThatSayNothingLeaveNoPopup) {
    open_document("alpha beta\n");
    const auto provider = provide();

    point_at(7);
    ASSERT_TRUE(wait_until([&] { return provider->asked.size() == 1; }));
    provider->reply(0, core::Hover{});

    EXPECT_FALSE(hover().isVisible());
    EXPECT_FALSE(window_->hover_controller()->pending());
}

TEST_F(HoverWindowTest, TheDiagnosticsAtThePositionAreShownWithoutAnyProvider) {
    open_document("alpha beta\n");
    mark({{.range = {{0, 6}, {0, 10}},
           .severity = core::DiagnosticSeverity::warning,
           .message = "beta is odd\nreally",
           .source = "lint",
           .code = "W12"}});

    point_at(7);
    ASSERT_TRUE(wait_until([&] { return hover().isVisible(); }));

    const QString shown = hover().plain_text();
    EXPECT_TRUE(shown.contains("beta is odd\nreally") ||
                shown.contains(QString::fromUtf8("beta is odd\u2028really")))
        << shown.toStdString();
    EXPECT_TRUE(shown.contains("lint (W12)")) << shown.toStdString();
    EXPECT_EQ(hover().range(), (std::pair<std::size_t, std::size_t>(6, 10)));
    point_at(1);
    wait_ms(400);
    EXPECT_FALSE(hover().isVisible()) << "no diagnostic at the other word, which closes it";
}

TEST_F(HoverWindowTest, TheDiagnosticsComeBeforeTheHoversOfTheProviders) {
    open_document("alpha beta\n");
    mark({{.range = {{0, 6}, {0, 10}}, .message = "an error here"}});
    const auto provider = provide();

    show_hover(provider, 7, said("about beta"));

    ASSERT_TRUE(hover().isVisible());
    const QString shown = hover().plain_text();
    ASSERT_TRUE(shown.contains("an error here"));
    ASSERT_TRUE(shown.contains("about beta"));
    EXPECT_LT(shown.indexOf("an error here"), shown.indexOf("about beta"));
}

TEST_F(HoverWindowTest, TheGravestDiagnosticComesFirst) {
    open_document("alpha beta\n");
    mark({{.range = {{0, 6}, {0, 10}},
           .severity = core::DiagnosticSeverity::information,
           .message = "info"},
          {.range = {{0, 6}, {0, 10}},
           .severity = core::DiagnosticSeverity::error,
           .message = "bad"}});

    point_at(7);
    ASSERT_TRUE(wait_until([&] { return hover().isVisible(); }));

    const QString shown = hover().plain_text();
    EXPECT_LT(shown.indexOf("bad"), shown.indexOf("info"));
}

TEST_F(HoverWindowTest, TheHoversOfAllProvidersAreShownInTheOrderOfTheProviders) {
    open_document("alpha beta\n");
    const auto first = provide();
    const auto second = provide();

    point_at(7);
    ASSERT_TRUE(wait_until([&] { return first->asked.size() == 1 && second->asked.size() == 1; }));
    // The later registration comes first, and the answers come in the other order.
    first->reply(0, said("from the first"));
    EXPECT_FALSE(hover().isVisible()) << "it waits for the second";
    second->reply(0, said("from the second"));

    ASSERT_TRUE(hover().isVisible());
    const QString shown = hover().plain_text();
    EXPECT_LT(shown.indexOf("from the second"), shown.indexOf("from the first"));
}

TEST_F(HoverWindowTest, AProviderThatFailsIsLoggedAndTheOthersAreShown) {
    open_document("alpha beta\n");
    const auto broken = provide();
    const auto fine = provide();

    point_at(7);
    ASSERT_TRUE(wait_until([&] { return broken->asked.size() == 1 && fine->asked.size() == 1; }));
    broken->fail(0, "it broke");
    fine->reply(0, said("still here"));

    ASSERT_TRUE(hover().isVisible());
    EXPECT_TRUE(hover().plain_text().contains("still here"));
    EXPECT_TRUE(std::ranges::any_of(logger_->entries(), [](const auto& entry) {
        return entry.message.find("it broke") != std::string::npos;
    }));
}

TEST_F(HoverWindowTest, AllTheMarkdownIsDrawnAndOnlyWebAddressesAreLinks) {
    open_document("alpha beta\n");
    const auto provider = provide();

    show_hover(provider, 7,
               said("# Title\n\nA *slanted* [site](https://example.org/a) and "
                    "[run](command:workbench.action.quit).\n\n- one\n- two\n\n```ts\nlet a;\n```"));

    ASSERT_TRUE(hover().isVisible());
    const QString shown = hover().plain_text();
    for (const char* part : {"Title", "A slanted site and run.", "one", "two", "let a;"}) {
        EXPECT_TRUE(shown.contains(part)) << part << " in " << shown.toStdString();
    }
    EXPECT_EQ(links(),
              (std::vector<std::pair<QString, QString>>{{"site", "https://example.org/a"}}));
}

TEST_F(HoverWindowTest, HtmlInTheMarkdownIsShownAsText) {
    open_document("alpha beta\n");
    const auto provider = provide();

    show_hover(provider, 7, said("<b>not bold</b> <a href=\"javascript:1\">no</a>"));

    ASSERT_TRUE(hover().isVisible());
    EXPECT_TRUE(hover().plain_text().contains("<b>not bold</b>"));
    EXPECT_TRUE(links().empty());
}

TEST_F(HoverWindowTest, ALinkOpensOnlyAfterTheQuestionAboutExternalWebsites) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("[site](https://example.org/a)"));
    ASSERT_TRUE(hover().isVisible());
    ASSERT_EQ(links().size(), 1u);

    answer_with("Open");
    Q_EMIT hover().browser() -> anchorClicked(QUrl(links()[0].second));

    EXPECT_EQ(prompt_text_,
              "Do you want Anvil to open the external website?|https://example.org/a");
    ASSERT_EQ(opened_urls_.size(), 1u);
    EXPECT_EQ(opened_urls_[0].toString(), "https://example.org/a");
    EXPECT_FALSE(hover().isVisible()) << "the hover closes as the link is followed";
}

TEST_F(HoverWindowTest, ACommandLinkRunsNothingEvenWhenItIsClicked) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("[run](command:workbench.action.quit)"));
    ASSERT_TRUE(hover().isVisible());

    Q_EMIT hover().browser() -> anchorClicked(QUrl("command:workbench.action.quit"));

    EXPECT_TRUE(opened_urls_.empty());
    EXPECT_TRUE(prompt_text_.isEmpty());
    EXPECT_TRUE(window_->isVisible());
}

TEST_F(HoverWindowTest, TheHoverStaysWhileThePointerIsOnItsRangeAndOnItself) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("x", core::Range{{0, 6}, {0, 10}}));
    ASSERT_TRUE(hover().isVisible());

    point_at(8);
    point_at(9);
    wait_ms(ui::HoverController::hiding_delay + 150);
    EXPECT_TRUE(hover().isVisible()) << "on the range";
    EXPECT_EQ(provider->asked.size(), 1u) << "and not asked again";

    leave_view();
    enter_hover();
    wait_ms(ui::HoverController::hiding_delay + 150);
    EXPECT_TRUE(hover().isVisible()) << "on the hover";

    leave_hover();
    ASSERT_TRUE(wait_until([&] { return !hover().isVisible(); }));
}

TEST_F(HoverWindowTest, TheHoverClosesAfterTheHidingDelayWhenThePointerLeavesTheEditor) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("x"));
    ASSERT_TRUE(hover().isVisible());

    leave_view();
    wait_ms(100);
    EXPECT_TRUE(hover().isVisible()) << "not at once";

    EXPECT_TRUE(wait_until([&] { return !hover().isVisible(); }));
    EXPECT_EQ(window_->hover_controller()->held(), 0u);
}

TEST_F(HoverWindowTest, AnotherCharacterOutsideTheRangeAsksAgainAndTheNewHoverTakesThePlace) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("beta hover", core::Range{{0, 6}, {0, 10}}));
    ASSERT_TRUE(hover().isVisible());

    point_at(1);
    ASSERT_TRUE(wait_until([&] { return provider->asked.size() == 2; }));
    EXPECT_EQ(provider->asked[1].position, (core::Position{0, 1}));
    provider->reply(1, said("alpha hover", core::Range{{0, 0}, {0, 5}}));

    EXPECT_TRUE(hover().isVisible());
    EXPECT_TRUE(hover().plain_text().contains("alpha hover"));
    EXPECT_FALSE(hover().plain_text().contains("beta hover"));
}

TEST_F(HoverWindowTest, ARequestThatIsNoLongerWantedIsCancelledAndItsAnswerIsNotShown) {
    open_document("alpha beta\n");
    const auto provider = provide();
    point_at(7);
    ASSERT_TRUE(wait_until([&] { return provider->asked.size() == 1; }));

    point_at(1);
    EXPECT_EQ(provider->cancels, 1);
    ASSERT_TRUE(wait_until([&] { return provider->asked.size() == 2; }));
    provider->reply(1, said("second"));

    EXPECT_TRUE(hover().plain_text().contains("second"));
    EXPECT_FALSE(window_->hover_controller()->pending());
}

TEST_F(HoverWindowTest, TheRequestIsCancelledWhenThePointerLeavesTheText) {
    open_document("alpha beta\n");
    const auto provider = provide();
    point_at(7);
    ASSERT_TRUE(wait_until([&] { return provider->asked.size() == 1; }));

    leave_view();

    EXPECT_EQ(provider->cancels, 1);
    EXPECT_FALSE(window_->hover_controller()->pending());
}

TEST_F(HoverWindowTest,
       TheRequestIsCancelledWhenTheDocumentChangesAndAnAnswerForAnOldVersionIsDropped) {
    open_document("alpha beta\n");
    const auto provider = provide();
    point_at(7);
    ASSERT_TRUE(wait_until([&] { return provider->asked.size() == 1; }));

    window_->view()->setFocus();
    type("x");
    EXPECT_EQ(provider->cancels, 1);

    point_at(7);
    ASSERT_TRUE(wait_until([&] { return provider->asked.size() == 2; }));
    // An edit that does not come from the editor leaves the request open, and the answer is old.
    window_->view()->document()->apply_edits(std::vector<core::Edit>{{0, 0, "zz"}});
    provider->reply(1, said("too late"));
    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, EscapeClosesTheHover) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("x"));
    ASSERT_TRUE(hover().isVisible());
    window_->view()->setFocus();

    key(Qt::Key_Escape);

    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, TypingClosesTheHover) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("x"));
    ASSERT_TRUE(hover().isVisible());

    type("q");

    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, ScrollingClosesTheHover) {
    std::string text;
    for (int i = 0; i < 200; ++i) {
        text += "line " + std::to_string(i) + "\n";
    }
    open_document(text);
    const auto provider = provide();
    show_hover(provider, 2, said("x"));
    ASSERT_TRUE(hover().isVisible());

    window_->view()->verticalScrollBar()->setValue(60);

    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, AClickInTheEditorClosesTheHover) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("x"));
    ASSERT_TRUE(hover().isVisible());

    click_at(1);

    EXPECT_FALSE(hover().isVisible());
    wait_ms(100);
    EXPECT_FALSE(hover().isVisible()) << "and the click does not ask again";
}

TEST_F(HoverWindowTest, AClickThatLeavesTheCaretWhereItWasClosesTheHover) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("x"));
    ASSERT_TRUE(hover().isVisible());

    click_at(0);

    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, MovingTheCaretWithAKeyClosesTheHover) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("x"));
    ASSERT_TRUE(hover().isVisible());
    window_->view()->setFocus();

    key(Qt::Key_Right);

    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, ScrollingSidewaysClosesTheHover) {
    open_document(std::string(400, 'a') + " beta\n");
    const auto provider = provide();
    show_hover(provider, 1, said("x"));
    ASSERT_TRUE(hover().isVisible());
    ASSERT_GT(window_->view()->horizontalScrollBar()->maximum(), 0);

    window_->view()->horizontalScrollBar()->setValue(20);

    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, ResizingTheEditorClosesTheHover) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("x"));
    ASSERT_TRUE(hover().isVisible());

    QResizeEvent resize(window_->view()->size() + QSize(10, 0), window_->view()->size());
    QApplication::sendEvent(window_->view(), &resize);

    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, HidingTheEditorClosesTheHover) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("x"));
    ASSERT_TRUE(hover().isVisible());

    window_->view()->hide();

    EXPECT_FALSE(hover().isVisible());
    EXPECT_EQ(window_->hover_controller()->held(), 0u);
}

TEST_F(HoverWindowTest, ChangingTheEditorClosesTheHover) {
    open_document("alpha beta\n");
    const auto provider = provide();
    show_hover(provider, 7, said("x"));
    ASSERT_TRUE(hover().isVisible());

    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("b.txt", "other\n").string())));

    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, TheExtensionHostIsToldWhenTheHoverIsGone) {
    open_document("alpha beta\n");
    const auto provider = provide();
    const auto lease = std::make_shared<int>(1);
    show_hover(provider, 7, said("x", std::nullopt, lease));
    ASSERT_TRUE(hover().isVisible());
    EXPECT_EQ(lease.use_count(), 2) << "the hover holds what the provider keeps for it";

    hover().dismiss();

    EXPECT_EQ(lease.use_count(), 1);
    EXPECT_EQ(window_->hover_controller()->held(), 0u);
}

TEST_F(HoverWindowTest, TheHoverSettingCanTurnItOff) {
    open_document("alpha beta\n", R"j({"editor.hover.delay": 10, "editor.hover.enabled": "off"})j");
    const auto provider = provide();

    point_at(7);
    wait_ms(150);

    EXPECT_TRUE(provider->asked.empty());
}

TEST_F(HoverWindowTest, WithOnKeyboardModifierTheHoverNeedsTheKeyOfGoToDefinition) {
    open_document("alpha beta\n",
                  R"j({"editor.hover.delay": 10, "editor.hover.enabled": "onKeyboardModifier"})j");
    const auto provider = provide();

    point_at(7);
    wait_ms(150);
    EXPECT_TRUE(provider->asked.empty());

    point_at(8, Qt::ControlModifier);
    EXPECT_TRUE(wait_until([&] { return provider->asked.size() == 1; }));
}

TEST_F(HoverWindowTest, TheCommandShowsTheHoverAtTheCaretWhateverTheSettingIs) {
    open_document("alpha beta\n", R"j({"editor.hover.delay": 10, "editor.hover.enabled": "off"})j");
    const auto provider = provide();
    window_->view()->select_range(core::Selection::caret(7));

    window_->commands().execute("editor.action.showHover");

    ASSERT_EQ(provider->asked.size(), 1u) << "at once, without waiting for the pointer";
    EXPECT_EQ(provider->asked[0].position, (core::Position{0, 7}));
    provider->reply(0, said("at the caret"));
    ASSERT_TRUE(hover().isVisible());
    EXPECT_TRUE(window_->hover_controller()->explicit_hover());
}

TEST_F(HoverWindowTest, AHoverAskedForWithTheKeyboardStaysWhereThePointerGoes) {
    open_document("alpha beta\n");
    const auto provider = provide();
    window_->view()->select_range(core::Selection::caret(7));
    window_->commands().execute("editor.action.showHover");
    provider->reply(0, said("at the caret"));
    ASSERT_TRUE(hover().isVisible());

    point_at(1);
    wait_ms(100);
    EXPECT_EQ(provider->asked.size(), 1u) << "the pointer is not asked about";
    leave_view();
    wait_ms(ui::HoverController::hiding_delay + 150);

    EXPECT_TRUE(hover().isVisible());
    EXPECT_EQ(provider->asked.size(), 1u);
    window_->view()->setFocus();
    key(Qt::Key_Escape);
    EXPECT_FALSE(hover().isVisible());
}

TEST_F(HoverWindowTest, TheProvidersOfExtensionsAreInTheRegistryAndLeaveWithTheirHandles) {
    extension_dirs_ = {ANVIL_HOVERS_EXTENSION};
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(wait_until([&] { return window_->hover_providers().size() == 1; }));

    window_->bridge().host()->language_features().clear();

    EXPECT_EQ(window_->hover_providers().size(), 0u);
}

TEST_F(HoverWindowTest, TheHoverOfAnExtensionsProviderComesThroughTheExtensionHost) {
    extension_dirs_ = {ANVIL_HOVERS_EXTENSION};
    settings_file_ = write("settings.json", quick);
    create_window(true);
    if (!window_) {
        return;
    }
    ASSERT_TRUE(window_->open_file(QString::fromStdString(write("a.txt", "words\n").string())));
    window_->activateWindow();
    ASSERT_TRUE(QTest::qWaitForWindowActive(window_.get()));
    window_->view()->setFocus();
    ASSERT_TRUE(wait_until([&] { return window_->hover_providers().size() == 1; }));

    point_at(2);

    ASSERT_TRUE(wait_until([&] { return hover().isVisible(); }));
    EXPECT_NE(hover().plain_text().indexOf("bold and code"), -1);
}

TEST_F(HoverWindowTest, TheCaretInADiagnosticShowsItsHoverWithoutAProvider) {
    open_document("alpha beta\n");
    mark({{.range = {{0, 0}, {0, 5}}, .message = "at the end"}});
    window_->view()->select_range(core::Selection::caret(5));

    window_->commands().execute("editor.action.showHover");

    ASSERT_TRUE(hover().isVisible());
    EXPECT_TRUE(hover().plain_text().contains("at the end"));
}

TEST_F(HoverWindowTest, ControlKControlIIsTheKeyOfTheCommand) {
    open_document("alpha beta\n");
    const auto provider = provide();
    window_->view()->select_range(core::Selection::caret(7));

    key(Qt::Key_K, Qt::ControlModifier);
    key(Qt::Key_I, Qt::ControlModifier);

    EXPECT_EQ(provider->asked.size(), 1u);
}

TEST_F(HoverWindowTest, TheHoverHasNothingToShowPastTheEndOfALine) {
    open_document("alpha\nbeta\n");
    const auto provider = provide();
    const QRect end = window_->view()->cursor_rect(5);
    const QPoint far(end.right() + 200, end.center().y());
    QMouseEvent event(QEvent::MouseMove, QPointF(far),
                      window_->view()->viewport()->mapToGlobal(QPointF(far)), Qt::NoButton,
                      Qt::NoButton, Qt::NoModifier);
    QApplication::sendEvent(window_->view()->viewport(), &event);
    wait_ms(100);

    EXPECT_TRUE(provider->asked.empty());
}

TEST_F(HoverWindowTest, TheHoverIsPutAboveTheLineAndKeepsToTheWindow) {
    open_document("alpha\nbeta\ngamma\ndelta\nepsilon\n");
    const auto provider = provide();

    show_hover(provider, 20, said("a hover"));

    ASSERT_TRUE(hover().isVisible());
    const QRect caret = window_->view()->cursor_rect(20);
    const QPoint top = window_->view()->viewport()->mapTo(window_.get(), caret.topLeft());
    EXPECT_EQ(hover().geometry().bottom() + 1, top.y()) << "right above the line";
    EXPECT_TRUE(window_->rect().contains(hover().geometry()));
}

TEST_F(HoverWindowTest, ALongHoverIsLimitedInHeightAndScrolls) {
    open_document("alpha\nbeta\ngamma\n");
    window_->resize(1000, 900);
    const auto provider = provide();
    std::string many;
    for (int i = 0; i < 80; ++i) {
        many += "paragraph " + std::to_string(i) + "\n\n";
    }

    show_hover(provider, 8, said(many));

    ASSERT_TRUE(hover().isVisible());
    EXPECT_LE(hover().height(), ui::HoverWidget::max_height + 2);
    EXPECT_GT(hover().browser()->verticalScrollBar()->maximum(), 0);
    EXPECT_LE(hover().width(), ui::HoverWidget::max_width + 2);
}

TEST_F(HoverWindowTest, DrawsTheHover) {
    open_document("let value = compute(1);\nvalue;\n");
    mark({{.range = {{0, 4}, {0, 9}},
           .severity = core::DiagnosticSeverity::error,
           .message = "'value' is declared but never read.",
           .source = "ts",
           .code = "6133",
           .code_target = "https://example.org/6133"}});
    const auto provider = provide();

    show_hover(provider, 5,
               said("```ts\nlet value: number\n```\n---\nThe **value** of the call, "
                    "see [the docs](https://example.org/docs).\n\n- first\n- second\n\n"
                    "> quoted"));

    ASSERT_TRUE(hover().isVisible());
    QApplication::processEvents();
    const QImage image = window_->grab().toImage();
    EXPECT_GT(image.width(), 100);
    if (const char* directory = std::getenv("ANVIL_SCREENSHOT_DIR")) {
        image.save(QString::fromUtf8(directory) + "/hover.png");
    }
}
