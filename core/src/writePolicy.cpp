#include "harmony/core/writePolicy.h"

#include "harmony/core/modelInfo.h"
#include "harmony/core/remoteCatalog.h"

#include <algorithm>

namespace harmony {

bool skinBelongs(const ModelInfo& model, int skin) {
    if (!model.known || skin < 0) return false;
    const auto* catalog = catalogModel(model.id);  // known — значит запись есть
    return catalog != nullptr && std::ranges::find(catalog->skins, skin) != catalog->skins.end();
}

// Правила применяются по порядку шага W1; решение одно для документа и для модели без
// документа, поэтому UI нигде не повторяет их сам.
WriteDecision canWriteTo(const ModelInfo& model, bool formatWrites, int skin,
                         std::string_view grantedModel, std::string_view format,
                         bool nativeIsSourceImage, bool familyWriter) {
    if (!model.known) {
        return {WriteVerdict::UnknownModel, "no target model, or it is not in the catalog"};
    }
    if (!formatWrites) {
        // Правило 18: причина называет обе величины — формат документа и его целевую модель.
        std::string reason = "format " + std::string(format.empty() ? "this document" : format) +
                             " is not written to the remote (model " + model.id + ")";
        if (nativeIsSourceImage) {
            reason += ": its native file stays the original image, the edited project is saved as JSON";
        }
        return {WriteVerdict::WrongFormat, reason};
    }
    if (!familyWriter) {
        std::string reason = "format " + std::string(format.empty() ? "this document" : format) +
                             " has no writer for model " + model.id;
        if (nativeIsSourceImage) {
            reason += ": its native file stays the original image, the edited project is saved as JSON";
        }
        return {WriteVerdict::WrongFormat, reason};
    }
    if (skin >= 0 && !skinBelongs(model, skin)) {
        return {WriteVerdict::ModelMismatch, "the file identity does not belong to the target model"};
    }
    const auto* catalog = catalogModel(model.id);  // known — значит запись есть
    if (catalog != nullptr && catalog->configWriteTested) {
        return {WriteVerdict::Allowed, "writing is confirmed on the real remote"};
    }
    // Разрешение (D3) действует только на один прогон и только модели самого документа:
    // каталог оно не меняет, поэтому решение без разрешения остаётся прежним.
    if (!grantedModel.empty() && grantedModel == model.id) {
        return {WriteVerdict::ExperimentalGranted,
                "writing is not confirmed on a real remote; this run is an experimental check for model " +
                std::string(model.id)};
    }
    return {WriteVerdict::Experimental, "the format is understood but writing is untested on this model"};
}

WriteDecision canWriteTo(const ConfigDocument& document, std::string_view grantedModel) {
    const auto capabilities = document.backend()->capabilities();
    return canWriteTo(document.targetModel(), document.backend()->canWriteToRemote(),
                      document.identity().skin, grantedModel,
                      formatName(document.backend()->format()), capabilities.nativeIsSourceImage,
                      capabilities.nativeWriter && hasUserXmlWriter(document.targetModel().architecture));
}

} // namespace harmony
