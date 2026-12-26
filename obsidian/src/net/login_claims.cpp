#include "obsidian/net/login_claims.hpp"

#include "obsidian/base/time.hpp"

namespace obsidian::net {

base::JsonValue build_client_data(const ClientIdentity& identity) {
    base::JsonValue root = base::JsonValue::object();
    root["ClientRandomId"] = base::JsonValue(static_cast<double>(base::monotonic_nanoseconds()));
    root["DeviceOS"] = base::JsonValue(static_cast<int>(identity.device_os == "Android" ? 7 : 1));
    root["DeviceModel"] = base::JsonValue(identity.device_os);
    root["DeviceId"] = base::JsonValue(identity.device_id);
    root["LanguageCode"] = base::JsonValue(identity.language);
    root["GameVersion"] = base::JsonValue("1.26.70");
    root["ServerAddress"] = base::JsonValue("");
    root["SelfSignedId"] = base::JsonValue(identity.device_id);
    root["SkinId"] = base::JsonValue("Standard_Custom");
    root["SkinData"] = base::JsonValue("{}");
    root["SkinImageHeight"] = base::JsonValue(64);
    root["SkinImageWidth"] = base::JsonValue(64);
    root["ThirdPartyName"] = base::JsonValue(identity.display_name);
    root["ThirdPartyNameOnly"] = base::JsonValue(identity.offline);
    root["MaxViewDistance"] = base::JsonValue(16);
    root["MemoryTier"] = base::JsonValue(3);
    root["PlatformType"] = base::JsonValue(identity.device_os == "Android" ? 2 : 1);
    root["UIProfile"] = base::JsonValue(1);
    root["CurrentInputMode"] = base::JsonValue(identity.device_os == "Android" ? 2 : 1);
    root["DefaultInputMode"] = base::JsonValue(identity.device_os == "Android" ? 2 : 1);
    return root;
}

}  // namespace obsidian::net
