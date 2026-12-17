#include "std_include.hpp"
#include "callback_test_utils.hpp"
#include <user_callback_dispatch.hpp>

namespace sogen::syscalls
{
    hmenu handle_NtUserCreatePopupMenu(const syscall_context& c);
    BOOL handle_NtUserTrackPopupMenuEx(const syscall_context& c, hmenu menu, UINT flags, int x, int y, hwnd owner, emulator_pointer params);
    uint64_t handle_NtUserMessageCall(const syscall_context& c, hwnd hwnd, UINT msg, uint64_t w_param, uint64_t l_param,
                                      uint64_t result_info, DWORD type, BOOL ansi);
    uint64_t completion_NtUserMessageCall(const syscall_context& c, hwnd hwnd, UINT msg, uint64_t w_param, uint64_t l_param,
                                          uint64_t result_info, DWORD type, BOOL ansi);
}

namespace sogen::test
{
    namespace
    {
        constexpr uint64_t k_callback_message_id = 0x02;
        constexpr emulator_pointer k_window_proc = 0x140001000;

        struct popup_menu_backend final : public ui_backend
        {
            std::optional<uint32_t> selected{};
            std::optional<ui_popup_menu_desc> last_desc{};
            size_t calls{};

            void set_event_sink(event_sink) override
            {
            }

            void pump_events() override
            {
            }

            std::optional<uint32_t> track_popup_menu(const ui_popup_menu_desc& desc) override
            {
                ++this->calls;
                this->last_desc = desc;
                return this->selected;
            }
        };

        struct message_callback_arguments
        {
            uint64_t pwnd{};
            uint32_t msg{};
            uint64_t w_param{};
            uint64_t l_param{};
        };

        class PopupMenuTest : public testing::Test
        {
          protected:
            void SetUp() override
            {
                auto backend = std::make_unique<popup_menu_backend>();
                this->backend = backend.get();
                emulator_settings settings{.use_relative_time = true};
                settings.emulation_root = get_emulator_root();
                emulator_callbacks callbacks{};
                if (enable_verbose_logging())
                {
                    callbacks.on_stdout = [](const std::string_view data) { std::cout << data; };
                }
                emulator_interfaces interfaces{};
                interfaces.ui = std::move(backend);
                interfaces.socket_factory = network::create_static_socket_factory();
                interfaces.dns_lookup = create_sample_dns_lookup();
                this->emu = std::make_unique<windows_emulator>(create_x86_64_emulator_from_environment(),
                                                               get_sample_app_settings(sample_configuration{}), settings,
                                                               std::move(callbacks), std::move(interfaces));
                this->emu->setup_process_if_necessary();
                this->result_address = this->emu->memory.allocate_memory(0x1000, memory_permission::read_write);
            }

            syscall_context context()
            {
                auto& vcpu = this->emu->vcpu(0);
                return {.win_emu = *this->emu,
                        .emu = vcpu.cpu,
                        .vcpu = vcpu,
                        .proc = this->emu->process,
                        .trap_stack_pointer = vcpu.cpu.read_stack_pointer()};
            }

            hwnd create_window(const uint32_t style, const int x, const int y, const int width, const int height, const hwnd parent = 0,
                               const emulator_pointer wnd_proc = k_window_proc)
            {
                auto [handle, win] = this->emu->process.windows.create(this->emu->memory);
                win.thread_id = this->emu->vcpu(0).active_thread->id;
                win.handle = handle.bits;
                win.parent_handle = parent;
                win.class_name = u"Window";
                win.style = style;
                win.x = x;
                win.y = y;
                win.width = width;
                win.height = height;
                win.wnd_proc = wnd_proc;
                return win.handle;
            }

            hmenu create_menu(const std::vector<menu_item>& items)
            {
                const auto menu = syscalls::handle_NtUserCreatePopupMenu(this->context());
                auto* menu_object = this->emu->process.menus.get(menu);
                EXPECT_NE(nullptr, menu_object);
                if (menu_object)
                {
                    menu_object->items = items;
                    menu_object->sync_guest_items(this->emu->memory);
                }
                return menu;
            }

            DWORD last_error()
            {
                return this->emu->vcpu(0).active_thread->teb64->read().LastErrorValue;
            }

            template <typename OnCallback>
            uint64_t complete_message_call(const syscall_context& call, const hwnd window, const UINT message, const uint64_t w_param,
                                           const uint64_t l_param, const DWORD type, OnCallback on_callback)
            {
                const auto call_result =
                    syscalls::handle_NtUserMessageCall(call, window, message, w_param, l_param, this->result_address, type, FALSE);
                return complete_callbacks(
                    call, call_result,
                    [&](const syscall_context& completion) {
                        return syscalls::completion_NtUserMessageCall(completion, window, message, w_param, l_param, this->result_address,
                                                                      type, FALSE);
                    },
                    on_callback);
            }

            popup_menu_backend* backend{};
            std::unique_ptr<windows_emulator> emu{};
            uint64_t result_address{};
        };
    }

    TEST_F(PopupMenuTest, TrackPopupMenuExReturnsSelectionThroughCommandMessage)
    {
        const auto owner = this->create_window(WS_POPUP | WS_VISIBLE, 100, 120, 300, 200);
        const auto menu = this->create_menu({
            {.id = 101, .type = MF_STRING, .state = MF_CHECKED, .text = u"&Open"},
            {.id = 0, .type = MF_SEPARATOR, .text = {}},
            {.id = 103, .type = MF_STRING, .state = MF_GRAYED | MF_DISABLED, .text = u"&Disabled"},
            {.id = 104, .submenu = 0x1234, .type = MF_POPUP, .state = MF_UNCHECKED, .text = u"&Submenu"},
        });
        this->backend->selected = 101;

        EXPECT_EQ(TRUE, syscalls::handle_NtUserTrackPopupMenuEx(this->context(), menu, TPM_RIGHTBUTTON, 20, 30, owner, 0));
        EXPECT_EQ(0u, this->last_error());
        ASSERT_EQ(1u, this->backend->calls);
        const auto& desc = *this->backend->last_desc;
        EXPECT_EQ(owner, desc.owner);
        EXPECT_EQ(TPM_RIGHTBUTTON, desc.flags);
        EXPECT_EQ(20, desc.x);
        EXPECT_EQ(30, desc.y);
        ASSERT_EQ(4u, desc.items.size());
        EXPECT_EQ(101u, desc.items[0].id);
        EXPECT_EQ(u"Open", desc.items[0].text);
        EXPECT_TRUE(desc.items[0].checked);
        EXPECT_TRUE(desc.items[1].separator);
        EXPECT_TRUE(desc.items[2].disabled);
        EXPECT_EQ(u"Disabled", desc.items[2].text);
        EXPECT_TRUE(desc.items[3].submenu);
        EXPECT_EQ(u"Submenu", desc.items[3].text);

        const auto& queue = this->emu->vcpu(0).active_thread->message_queue;
        ASSERT_EQ(1u, queue.size());
        EXPECT_EQ(owner, queue.back().window);
        EXPECT_EQ(WM_COMMAND, queue.back().message);
        EXPECT_EQ(101u, queue.back().wParam);
        EXPECT_EQ(0u, queue.back().lParam);
    }

    TEST_F(PopupMenuTest, TrackPopupMenuExReturnCommandReturnsIdWithoutCommandMessage)
    {
        const auto owner = this->create_window(WS_POPUP | WS_VISIBLE, 0, 0, 100, 100);
        const auto menu = this->create_menu({{.id = 42, .type = MF_STRING, .text = u"Choose"}});
        this->backend->selected = 42;

        EXPECT_EQ(42u, syscalls::handle_NtUserTrackPopupMenuEx(this->context(), menu, TPM_RETURNCMD | TPM_NONOTIFY, 0, 0, owner, 0));
        EXPECT_TRUE(this->emu->vcpu(0).active_thread->message_queue.empty());
        EXPECT_EQ(0u, this->last_error());
    }

    TEST_F(PopupMenuTest, TrackPopupMenuExCancelRespectsReturnCommand)
    {
        const auto owner = this->create_window(WS_POPUP | WS_VISIBLE, 0, 0, 100, 100);
        const auto menu = this->create_menu({{.id = 7, .type = MF_STRING, .text = u"Seven"}});
        this->backend->selected.reset();

        EXPECT_EQ(TRUE, syscalls::handle_NtUserTrackPopupMenuEx(this->context(), menu, 0, 0, 0, owner, 0));
        EXPECT_TRUE(this->emu->vcpu(0).active_thread->message_queue.empty());
        EXPECT_EQ(FALSE, syscalls::handle_NtUserTrackPopupMenuEx(this->context(), menu, TPM_RETURNCMD, 0, 0, owner, 0));
        EXPECT_TRUE(this->emu->vcpu(0).active_thread->message_queue.empty());
        EXPECT_EQ(0u, this->last_error());
    }

    TEST_F(PopupMenuTest, TrackPopupMenuExRejectsInvalidMenusWindowsAndEmptyMenus)
    {
        const auto owner = this->create_window(WS_POPUP | WS_VISIBLE, 0, 0, 100, 100);
        auto call = this->context();
        EXPECT_EQ(FALSE, syscalls::handle_NtUserTrackPopupMenuEx(call, 0xDEADBEEF, 0, 0, 0, owner, 0));
        EXPECT_EQ(1401u, this->last_error());
        EXPECT_EQ(0u, this->backend->calls);

        const auto empty_menu = this->create_menu({});
        EXPECT_EQ(FALSE, syscalls::handle_NtUserTrackPopupMenuEx(call, empty_menu, 0, 0, 0, owner, 0));
        EXPECT_EQ(0u, this->backend->calls);

        const auto menu = this->create_menu({{.id = 1, .type = MF_STRING, .text = u"One"}});
        EXPECT_EQ(FALSE, syscalls::handle_NtUserTrackPopupMenuEx(call, menu, 0, 0, 0, 0xBEEF, 0));
        EXPECT_EQ(1400u, this->last_error());
        EXPECT_EQ(0u, this->backend->calls);
    }

    TEST_F(PopupMenuTest, DefWindowProcRightButtonUpSendsContextMenuInScreenCoordinates)
    {
        const auto owner = this->create_window(WS_POPUP, 100, 200, 300, 200);
        const auto client_point = 12u | (34ull << 16);
        this->emu->memory.write_memory<uint64_t>(this->result_address, 0x1122334455667788ull);
        auto call = this->context();
        uint32_t seen_message{};
        uint64_t seen_w_param{};
        uint64_t seen_l_param{};

        const auto result = this->complete_message_call(call, owner, WM_RBUTTONUP, 0, client_point, FNID_DEFWINDOW, [&] {
            const auto rsp = call.emu.read_stack_pointer();
            const auto callout = this->emu->memory.read_memory<user_callout_frame>(rsp);
            EXPECT_EQ(k_callback_message_id, callout.api_number);
            const auto args = this->emu->memory.read_memory<message_callback_arguments>(callout.buffer);
            seen_message = args.msg;
            seen_w_param = args.w_param;
            seen_l_param = args.l_param;
            return uint64_t{77};
        });

        EXPECT_EQ(TRUE, result);
        EXPECT_EQ(WM_CONTEXTMENU, seen_message);
        EXPECT_EQ(owner, seen_w_param);
        const auto expected_screen = 112u | (234ull << 16);
        EXPECT_EQ(expected_screen, seen_l_param);
        EXPECT_EQ(0u, this->emu->memory.read_memory<uint64_t>(this->result_address));
    }

    TEST_F(PopupMenuTest, DefWindowProcChildContextMenuForwardsToParent)
    {
        const auto parent = this->create_window(WS_POPUP, 50, 60, 300, 200);
        const auto child = this->create_window(WS_CHILD | WS_VISIBLE, 10, 20, 100, 80, parent);
        const auto screen_point = 345u | (678ull << 16);
        auto call = this->context();
        uint32_t seen_message{};
        uint64_t seen_w_param{};
        uint64_t seen_l_param{};

        const auto result = this->complete_message_call(call, child, WM_CONTEXTMENU, child, screen_point, FNID_DEFWINDOW, [&] {
            const auto rsp = call.emu.read_stack_pointer();
            const auto callout = this->emu->memory.read_memory<user_callout_frame>(rsp);
            EXPECT_EQ(k_callback_message_id, callout.api_number);
            const auto args = this->emu->memory.read_memory<message_callback_arguments>(callout.buffer);
            seen_message = args.msg;
            seen_w_param = args.w_param;
            seen_l_param = args.l_param;
            return uint64_t{88};
        });

        EXPECT_EQ(TRUE, result);
        EXPECT_EQ(WM_CONTEXTMENU, seen_message);
        EXPECT_EQ(child, seen_w_param);
        EXPECT_EQ(screen_point, seen_l_param);
        EXPECT_EQ(0u, this->emu->memory.read_memory<uint64_t>(this->result_address));
    }
}
