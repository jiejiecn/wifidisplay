// SPDX-License-Identifier: GPL-3.0-only
// What can be asked of this machine without permissions and without changing the desktop.
#include <gtest/gtest.h>

#include "ed/host/clock.h"
#include "ed/host/gpu.h"
#include "ed/host/mac_permissions.h"
#include "ed/host/virtual_display.h"
#include "ed/net/clock.h"

namespace ed::host {
namespace {

TEST(Clock, IsTheOneOfTheNetworkLayer) {
    const std::uint64_t a = net::nowUs(), b = qpcNowUs(), c = net::nowUs();
    EXPECT_LE(a, b);
    EXPECT_LE(b, c);
}

TEST(Outputs, ListsOnePrimaryWithADecimalDisplayId) {
    const auto outputs = enumerateOutputs();
    if (outputs.empty()) GTEST_SKIP() << "no display";
    int primaries = 0;
    for (const OutputInfo& o : outputs) {
        EXPECT_GT(std::wcstoul(o.deviceName.c_str(), nullptr, 10), 0u);
        EXPECT_GT(o.rect.right, o.rect.left);
        EXPECT_GT(o.rect.bottom, o.rect.top);
        primaries += o.primary;
    }
    EXPECT_EQ(primaries, 1);
}

TEST(Gpus, ListsTheDefaultOneOnly) {
    const auto gpus = enumerateGpus();
    if (gpus.empty()) GTEST_SKIP() << "no Metal device";
    ASSERT_EQ(gpus.size(), 1u);
    EXPECT_FALSE(gpus[0].name.empty());
}

TEST(VirtualDisplays, RefusesWithoutCreatingAnything) {
    auto backend = createCgVirtualBackend();
    EXPECT_EQ(backend->slots(), virtualDisplaysSupported() ? 2 : 0);
    std::string error;
    EXPECT_FALSE(backend->add(2, 1920, 1080, 60, &error));
    EXPECT_FALSE(error.empty());
    EXPECT_FALSE(backend->add(-1, 1920, 1080, 60, &error));
    EXPECT_FALSE(backend->add(0, 0, 1080, 60, &error));
    EXPECT_FALSE(backend->add(0, 1920, 1080, 0, &error));
    EXPECT_FALSE(backend->setMode(0, 1920, 1080, 60, &error));
    EXPECT_FALSE(backend->find(0));
    backend->remove(0);
    backend->removeAll();
    for (const MonitorInfo& m : backend->monitors()) EXPECT_EQ(m.virtualSlot, -1);
}

TEST(Permissions, ScreenCaptureCanBeAskedAboutWithoutAPrompt) { (void)screenCaptureAllowed(); }

}  // namespace
}  // namespace ed::host
