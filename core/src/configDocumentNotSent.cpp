/**
 * @file configDocumentNotSent.cpp
 * @brief Пометка «не отправлять на пульт» и конфигурация для пульта без помеченного.
 *
 * Пометка хранится в модели (`Device::notSent`, `Activity::notSent`); в XML её пишет
 * `formats::writeUserConfiguration()` комментарием model::kNotSentMarker первым в <Device>
 * или <Activity>. Файл остаётся правильным для любого разборщика, а при записи на пульт
 * помеченное убирается целиком (см. ConfigDocument::toEzHex()).
 */

#include "configDocumentImpl.h"

#include <algorithm>

namespace harmony {

namespace {

/// Ищет активность по id и меняет пометку; NotFound — активности уже нет.
Result<void> markActivity(model::RemoteConfig& config, const std::string& activityId, bool notSent) {
    for (auto& activity : config.activities) {
        if (activity.id == activityId) {
            activity.notSent = notSent;
            return {};
        }
    }
    return makeError(ErrorCode::NotFound, "no activity %1", {activityId});
}

} // namespace

Result<void> ConfigDocument::setDeviceNotSent(const std::string& deviceId, bool notSent) {
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& config) -> Result<void> {
        model::Device* device = config.findDevice(deviceId);
        if (device == nullptr) {
            return makeError(ErrorCode::NotFound, "no device %1", {deviceId});
        }
        device->notSent = notSent;
        return {};
    });
}

Result<void> ConfigDocument::setActivityNotSent(const std::string& activityId, bool notSent) {
    return detail::mutateModel(*impl_, [&](model::RemoteConfig& config) -> Result<void> {
        const model::Activity* activity = config.findActivity(activityId);
        if (activity == nullptr) {
            return makeError(ErrorCode::NotFound, "no activity %1", {activityId});
        }
        if (activity->isPowerOff()) {
            return makeError(ErrorCode::Unsupported, "the remote needs the “turn everything off” activity");
        }
        return markActivity(config, activityId, notSent);
    });
}

std::vector<std::string> ConfigDocument::activitiesNotSent() const {
    std::vector<std::string> result;
    for (const auto& activity : impl_->model.activities) {
        if (impl_->model.isActivityNotSent(activity)) {
            result.push_back(activity.id);
        }
    }
    return result;
}

bool ConfigDocument::hasNotSent() const {
    const model::RemoteConfig& config = impl_->model;
    return std::ranges::any_of(config.devices, &model::Device::notSent) ||
           std::ranges::any_of(config.activities, &model::Activity::notSent);
}

namespace detail {

Result<std::vector<std::uint8_t>> remoteEzHex(const ConfigDocument& document,
                                           std::string_view grantedModel) {
    auto copy = document.activeConfiguration();
    if (!copy) return std::unexpected(copy.error());
    return copy->exportForRemote(grantedModel);
}

} // namespace detail

} // namespace harmony
