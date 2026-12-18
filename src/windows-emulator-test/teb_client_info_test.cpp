#include "std_include.hpp"

namespace sogen::test
{
    TEST(TebClientInfoTest, SampleProcessTebCarriesExecutableExpectedWindowsVersion)
    {
        auto emu = create_sample_emulator();
        emu.setup_process_if_necessary();

        ASSERT_NE(nullptr, emu.mod_manager.executable);
        ASSERT_TRUE(emu.vcpu(0).active_thread);
        const auto expected_windows_version = (static_cast<uint32_t>(emu.mod_manager.executable->subsystem_major_version) << 8) |
                                              emu.mod_manager.executable->subsystem_minor_version;
        const auto teb = emu.vcpu(0).active_thread->teb64->read();
        EXPECT_EQ(expected_windows_version, static_cast<uint32_t>(teb.Win32ClientInfo.arr[2]));
    }
}
