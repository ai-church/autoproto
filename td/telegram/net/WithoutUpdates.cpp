//
// autoproto: a connection that asks for no updates (see WithoutUpdates.h).
//
#include "td/telegram/net/WithoutUpdates.h"

#include "td/telegram/telegram_api.h"

#include "td/utils/as.h"
#include "td/utils/format.h"
#include "td/utils/logging.h"
#include "td/utils/tl_parsers.h"

namespace td {

bool wrap_without_updates(int32 tl_constructor) {
  return tl_constructor != telegram_api::auth_bindTempAuthKey::ID;
}

bool parse_pushed_update(Slice packet, bool without_updates) {
  if (!without_updates) {
    return true;
  }
  // updateShort#78d4dec1 update:Update date:int: the inner update's constructor follows the outer one
  return packet.size() >= 8 && as<int32>(packet.begin()) == telegram_api::updateShort::ID &&
         as<int32>(packet.begin() + 4) == telegram_api::updateLoginToken::ID;
}

tl_object_ptr<telegram_api::Updates> fetch_pushed_update(BufferSlice &packet, bool without_updates, bool &dropped) {
  dropped = !parse_pushed_update(packet.as_slice(), without_updates);
  if (dropped) {
    return nullptr;
  }
  TlBufferParser parser(&packet);
  auto updates = telegram_api::Updates::fetch(parser);
  parser.fetch_end();
  if (parser.get_error()) {
    // the update's size and first constructor, not a dump of it, which can hold messages
    int32 constructor = packet.size() >= 4 ? as<int32>(packet.as_slice().begin()) : 0;
    LOG(ERROR) << "Failed to fetch update: " << parser.get_error() << " at byte " << parser.get_error_pos() << ", "
               << packet.size() << " bytes, constructor " << format::as_hex(constructor);
    return nullptr;
  }
  return updates;
}

}  // namespace td
