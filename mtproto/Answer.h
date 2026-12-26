//
// mtproto/Answer.h — How Client::send turns an answer into the result its callback gets.
//
// td::fetch_result logs an answer that does not parse as a hex dump of the whole answer. An answer can hold
// messages (updates.getChannelDifference gives up to 100,000), and an answer stops parsing whenever Telegram's
// schema is ahead of ours, so Client::send parses with parse_answer instead, which logs one line without content.
//
#pragma once

#include "td/telegram/telegram_api.h"

#include "td/utils/buffer.h"
#include "td/utils/common.h"
#include "td/utils/format.h"
#include "td/utils/logging.h"
#include "td/utils/Slice.h"
#include "td/utils/Status.h"
#include "td/utils/tl_parsers.h"

#include <cstring>
#include <utility>

namespace mtproto {

// The request's name without its fields, e.g. "updates.getChannelDifference"
inline td::string request_name(const td::telegram_api::Function &function) {
  auto text = td::telegram_api::to_string(function);
  return text.substr(0, text.find_first_of(" \n{"));
}

// The answer's first constructor, or 0 if it is shorter than 4 bytes
inline td::int32 first_constructor(td::Slice answer) {
  td::int32 constructor = 0;
  if (answer.size() >= 4) {
    std::memcpy(&constructor, answer.data(), 4);
  }
  return constructor;
}

// Parses the answer to request. If it does not parse, one line is logged at ERROR: the request's name, the
// answer's size, its first constructor and the parser's error with its place; no byte of the answer. The error
// returned is the parser's, as from td::fetch_result.
template <class T>
td::Result<typename T::ReturnType> parse_answer(const T &request, const td::BufferSlice &answer) {
  td::TlBufferParser parser(&answer);
  auto result = T::fetch_result(parser);
  parser.fetch_end();
  const char *error = parser.get_error();
  if (error != nullptr) {
    LOG(ERROR) << "Can't parse the answer to " << request_name(request) << ": " << answer.size()
               << " bytes, constructor " << td::format::as_hex(first_constructor(answer.as_slice())) << ": " << error
               << " at byte " << parser.get_error_pos();
    return td::Status::Error(500, td::Slice(error));
  }
  return std::move(result);
}

// What Client::send's callback gets for an answer or an error from the network
template <class T>
td::Result<typename T::ReturnType> answer_to(const T &request, td::Result<td::BufferSlice> r_answer) {
  if (r_answer.is_error()) {
    return r_answer.move_as_error();
  }
  return parse_answer(request, r_answer.ok());
}

}  // namespace mtproto
