//
// autoproto: a connection that asks for no updates (mtproto::Client::Options::without_updates).
//
// Telegram pushes the updates of the account to every connection that has sent a request, private messages
// included. With without_updates, every request goes as invokeWithoutUpdates(query), so the connection is not
// subscribed, and what is pushed all the same is dropped before it is parsed: unread, unlogged and uncounted.
// The only push that is still parsed is updateShort with updateLoginToken, which sign-in by QR code needs.
//
#pragma once

#include "td/telegram/telegram_api.h"

#include "td/utils/buffer.h"
#include "td/utils/common.h"
#include "td/utils/Slice.h"

namespace td {

// invokeWithoutUpdates#bf9459b7 {X:Type} query:!X = X: its constructor in front of the query is the whole wrapper
constexpr int32 INVOKE_WITHOUT_UPDATES_ID = static_cast<int32>(0xbf9459b7);

// whether a request with this constructor goes wrapped: every one but the binding of a temporary key, which is
// not an API call
bool wrap_without_updates(int32 tl_constructor);

// whether a pushed packet is parsed: always without the option; with it only updateShort with updateLoginToken
bool parse_pushed_update(Slice packet, bool without_updates);

// what a pushed packet becomes. Asked for no updates and not the one let through: nullptr and dropped, with no
// byte of it read past its first two constructors, no log line and no count. Otherwise parsed; a packet that does
// not parse gives nullptr and one log line with its size and first constructor, never its content.
tl_object_ptr<telegram_api::Updates> fetch_pushed_update(BufferSlice &packet, bool without_updates, bool &dropped);

}  // namespace td
