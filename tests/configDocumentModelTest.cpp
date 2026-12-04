/**
 * @file configDocumentModelTest.cpp
 * @brief P9: модель — единственное содержимое документа, XML каждый раз собирается из неё.
 *
 * Поведение правок проверяет весь набор тестов без изменения ожиданий. Здесь только то,
 * что видно снаружи: текст не хранится отдельно, правка и отмена на самом большом
 * настоящем файле остаются быстрыми, а снимок отмены восстанавливает документ целиком.
 */

#include "dumpFiles.h"

#include "../core/src/configDocumentImpl.h"

#include "harmony/core/configBackend.h"
#include "harmony/core/configDocument.h"
#include "harmony/core/formats/userConfiguration.h"

#include <gtest/gtest.h>

#include <chrono>
#include <cstdint>
#include <filesystem>
#include <string>

namespace {

/// Самый большой UserConfiguration.xml в `backup/`; пусто — папки нет.
std::filesystem::path largestUserConfiguration() {
    const std::filesystem::path folder = std::filesystem::path(HARMONY_SOURCE_DIR) / "backup";
    std::filesystem::path best;
    std::uintmax_t size = 0;
    std::error_code error;
    for (std::filesystem::recursive_directory_iterator it(folder, error);
         !error && it != std::filesystem::recursive_directory_iterator(); it.increment(error)) {
        if (!it->is_regular_file() || it->path().filename() != "UserConfiguration.xml") {
            continue;
        }
        const auto current = it->file_size(error);
        if (!error && current > size) {
            size = current;
            best = it->path();
        }
    }
    return best;
}

} // namespace

// Текст не хранится: каждое обращение собирает его из модели, и он разбирается обратно
// в ту же модель. Тест белый: он проверяет устройство P9, у которого нет публичной операции.
TEST(ConfigDocumentModel, XmlIsBuiltFromTheModelOnEveryRead) {
    harmony::ConfigDocument::Impl impl;
    impl.model.properties = {{"version", "1.0"}};
    harmony::model::Device device;
    device.id = "100";
    device.label = "Старое";
    impl.model.devices.push_back(device);

    const auto changed = harmony::detail::mutateModel(
        impl, [](harmony::model::RemoteConfig& model) -> harmony::Result<void> {
            model.devices.front().label = "Новое";
            return {};
        });
    ASSERT_TRUE(changed) << changed.error().message;
    EXPECT_EQ(impl.model.devices.front().label, "Новое");

    const std::string text = harmony::detail::xmlText(impl);
    EXPECT_NE(text.find("<Label>Новое</Label>"), std::string::npos) << text;
    const auto parsed = harmony::formats::parseUserConfiguration(text);
    ASSERT_TRUE(parsed) << parsed.error().message;
    EXPECT_EQ(*parsed, impl.model);
}

// Неудачная правка модели оставляет модель прежней, а текст — её прежним отражением.
TEST(ConfigDocumentModel, FailedModelEditChangesNothing) {
    harmony::ConfigDocument::Impl impl;
    harmony::model::Device device;
    device.id = "100";
    device.label = "Старое";
    impl.model.devices.push_back(device);
    const std::string before = harmony::detail::xmlText(impl);

    const auto changed = harmony::detail::mutateModel(
        impl, [](harmony::model::RemoteConfig&) -> harmony::Result<void> {
            return harmony::makeError(harmony::ErrorCode::Format, "нельзя");
        });
    ASSERT_FALSE(changed);
    EXPECT_EQ(impl.model.devices.front().label, "Старое");
    EXPECT_EQ(harmony::detail::xmlText(impl), before);
}

// Правка, которая ничего не меняет, даёт тот же текст: писатель детерминирован.
TEST(ConfigDocumentModel, NoOpModelEditKeepsTheText) {
    harmony::ConfigDocument::Impl impl;
    harmony::model::Device device;
    device.id = "100";
    device.label = "Старое";
    impl.model.devices.push_back(device);
    const std::string before = harmony::detail::xmlText(impl);

    const auto changed = harmony::detail::mutateModel(
        impl, [](harmony::model::RemoteConfig& model) -> harmony::Result<void> {
            model.devices.front().label = "Старое"; // то же значение
            return {};
        });
    ASSERT_TRUE(changed) << changed.error().message;
    EXPECT_EQ(harmony::detail::xmlText(impl), before);
}

// Правка + отмена на самом большом файле должны укладываться в бюджет, заметный человеку.
// Бюджет — время одной правки с отменой, измеренное до перевода правок на модель (см. отчёт
// P3), допуск ×3 и запас на медленную машину. Без `backup/` тест пропускается.
TEST(ConfigDocumentModel, EditAndUndoStayFastOnTheLargestFile) {
    const std::filesystem::path file = largestUserConfiguration();
    if (file.empty()) {
        GTEST_SKIP() << "нет папки backup/ с настоящими файлами";
    }
    auto document = harmony::ConfigDocument::open(file);
    ASSERT_TRUE(document) << document.error().message;
    ASSERT_FALSE(document->model().devices.empty());
    const std::string id = document->model().devices.front().id;
    const std::string originalLabel = document->model().findDevice(id)->label;
    const harmony::ConfigDocument::Snapshot before = document->snapshot();

    constexpr int kRuns = 5;
    const auto start = std::chrono::steady_clock::now();
    for (int run = 0; run < kRuns; ++run) {
        ASSERT_TRUE(document->setDeviceLabel(id, "Измерение " + std::to_string(run)));
        ASSERT_TRUE(document->restore(before));
    }
    const auto elapsed = std::chrono::duration_cast<std::chrono::milliseconds>(
                             std::chrono::steady_clock::now() - start)
                             .count();
    const auto perEdit = elapsed / kRuns;
    EXPECT_EQ(document->model().findDevice(id)->label, originalLabel)
        << "после отмены имя устройства должно быть прежним";

    // 3 × 2 мс (измерено до перевода правок на модель) + запас на медленную машину.
    constexpr auto kBudgetMs = 3 * 2 + 50;
    EXPECT_LT(perEdit, kBudgetMs) << "правка + отмена заняли " << perEdit << " мс при бюджете " << kBudgetMs;
}
