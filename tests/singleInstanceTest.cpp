#include "../app/src/singleInstance.h"

#include <QEventLoop>
#include <QTemporaryDir>
#include <QTimer>
#include <gtest/gtest.h>

TEST(SingleInstance, ForwardsToOwnerAndAllowsRestartAfterRelease) {
    QTemporaryDir runtime;
    ASSERT_TRUE(runtime.isValid());
    const auto path = runtime.filePath("window.lock");
    using harmony::app::SingleInstance;
    using Start = SingleInstance::Start;

    QEventLoop events;
    int activations = 0;
    const auto activate = [&] {
        ++activations;
        events.quit();
    };
    SingleInstance primary(path);
    ASSERT_EQ(primary.start(activate), Start::Primary);
    SingleInstance second(path);
    ASSERT_EQ(second.start([] {}), Start::Forwarded);
    QTimer::singleShot(1000, &events, &QEventLoop::quit);
    events.exec();
    EXPECT_EQ(activations, 1);

    primary.release();
    SingleInstance restarted(path);
    EXPECT_EQ(restarted.start([] {}), Start::Primary);
}
