#include "std_include.hpp"

namespace sogen::test
{
    namespace
    {
        struct extended_state
        {
            uint64_t enabled_features{};
            uint64_t enabled_volatile_features{};
            uint64_t size{};
            uint8_t xsave_feature{};
        };

        extended_state read_extended_state(windows_emulator& emu)
        {
            return emu.process.kusd.access([](const KUSER_SHARED_DATA64& kusd) {
                return extended_state{
                    .enabled_features = kusd.XState.EnabledFeatures,
                    .enabled_volatile_features = kusd.XState.EnabledVolatileFeatures,
                    .size = kusd.XState.Size,
                    .xsave_feature = kusd.ProcessorFeatures.arr[PF_XSAVE_ENABLED],
                };
            });
        }
    }

    TEST(KusdXStateTest, XStateFollowsTheCpuXsaveSupport)
    {
        auto emu = create_sample_emulator();
        emu.start(1);

        auto* cpu = dynamic_cast<x86_64_cpu*>(&emu.emu().get_guest_cpu(0));
        ASSERT_NE(cpu, nullptr);

        const auto state = read_extended_state(emu);
        const bool supports_xsave = cpu->supports_xsave();
        EXPECT_EQ(state.enabled_features != 0, supports_xsave);
        EXPECT_EQ(state.enabled_volatile_features != 0, supports_xsave);
        EXPECT_EQ(state.size != 0, supports_xsave);
        EXPECT_EQ(state.xsave_feature != 0, supports_xsave);
    }
}
