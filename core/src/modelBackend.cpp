/**
 * @file modelBackend.cpp
 * @brief Вид ConfigBackend на документ, который хранит модель конфигурации.
 *
 * Документ правит модель; файл формата — способ её прочитать и сохранить. Поэтому вид отвечает на
 * вопросы о формате по полю модели (`sourceFormat`), а не по содержимому файла: один и тот же вид
 * работает для UserXml, хаба и импортированного образа.
 */

#include "configDocumentImpl.h"

#include "harmony/core/configBackend.h"

namespace harmony {

namespace detail {

/// Формат по имени в данных (значение поля `sourceFormat`); пусто или неизвестное имя — UserXml.
ConfigFormat sourceFormat(const model::RemoteConfig& model) {
    if (model.sourceFormat == model::kBinaryHidSourceFormat) return ConfigFormat::BinaryHid;
    return model.sourceFormat == model::kHubSourceFormat ? ConfigFormat::Hub : ConfigFormat::UserXml;
}

} // namespace detail

namespace {

/**
 * @brief Вид на содержимое ConfigDocument::Impl.
 *
 * Принадлежит самому Impl и живёт ровно столько же. Формат — решение читателя, поэтому он
 * хранится в модели и всегда совпадает с содержимым документа.
 */
class ModelBackend final : public ConfigBackend {
public:
    explicit ModelBackend(const ConfigDocument::Impl& impl) : impl_(impl) {}

    [[nodiscard]] ConfigFormat format() const override { return detail::sourceFormat(impl_.model); }
    [[nodiscard]] const model::RemoteConfig& model() const override { return impl_.model; }
    [[nodiscard]] const std::string& name() const override { return impl_.name; }
    [[nodiscard]] const std::filesystem::path& location() const override {
        if (!impl_.projectFile.empty()) return impl_.projectFile;
        return impl_.ezhexFile.empty() ? impl_.folder : impl_.ezhexFile;
    }
    [[nodiscard]] formats::RemoteIdentity identity() const override {
        if (detail::isMigrationDraft(impl_.model)) {
            return {.architecture = detail::targetModel(impl_).architecture, .skin = -1,
                    .flash = {}, .board = {}, .softwareType = -1};
        }
        return impl_.package ? impl_.package->identity : formats::RemoteIdentity{};
    }
    [[nodiscard]] BackendCapabilities capabilities() const override {
        BackendCapabilities caps;
        switch (format()) {
        case ConfigFormat::UserXml:
            // XML правится целиком и сохраняется в исходный .EZHex/ZIP.
            caps.writeToRemote = !detail::isMigrationDraft(impl_.model);
            caps.identityKnown = caps.writeToRemote;
            caps.saveToSource = true;
            caps.nativeWriter = true;
            caps.deviceTypesFromUserXml = true;   // словарь имён типов собран по этому формату
            break;
        case ConfigFormat::Hub:
            // Хаб правится и сохраняется в папку или .EZHex, но на пульт не пишется.
            caps.saveToSource = true;
            caps.nativeWriter = true;
            caps.identityKnown = false;
            break;
        case ConfigFormat::BinaryHid:
            // Исходный образ сохраняется рядом с проектом; правки в него не собираются.
            caps.importedApproximation = true;
            caps.nativeIsSourceImage = true;
            caps.powerStateKnown = false;
            break;
        }
        return caps;
    }

private:
    const ConfigDocument::Impl& impl_;
};

} // namespace

std::unique_ptr<const ConfigBackend> detail::makeBackend(const ConfigDocument::Impl& impl) {
    return std::make_unique<ModelBackend>(impl);
}

const ConfigBackend* ConfigDocument::backend() const {
    return impl_->backend.get();
}

} // namespace harmony
