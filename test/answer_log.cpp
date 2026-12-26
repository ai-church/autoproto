//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
// Offline tests: an answer that does not parse is logged as one line without its content (mtproto/Answer.h,
// td::fetch_result), and a string that is not UTF-8 is logged by its size only (TlBufferParser).
//
#include "mtproto/Answer.h"

#include "td/telegram/net/NetQuery.h"
#include "td/telegram/telegram_api.h"

#include "td/utils/buffer.h"
#include "td/utils/common.h"
#include "td/utils/logging.h"
#include "td/utils/Slice.h"
#include "td/utils/Status.h"
#include "td/utils/tests.h"
#include "td/utils/tl_parsers.h"

#include <utility>

namespace {

// Keeps what is logged while it lives, at WARNING and above
class CapturedLog final : public td::LogInterface {
 public:
  CapturedLog() : old_(td::log_interface), old_verbosity_(GET_VERBOSITY_LEVEL()) {
    td::log_interface = this;
    SET_VERBOSITY_LEVEL(VERBOSITY_NAME(WARNING));
  }
  CapturedLog(const CapturedLog &) = delete;
  CapturedLog &operator=(const CapturedLog &) = delete;
  CapturedLog(CapturedLog &&) = delete;
  CapturedLog &operator=(CapturedLog &&) = delete;
  ~CapturedLog() final {
    SET_VERBOSITY_LEVEL(old_verbosity_);
    td::log_interface = old_;
  }

  void do_append(int /*log_level*/, td::CSlice slice) final {
    lines_.push_back(slice.str());
  }

  const td::vector<td::string> &lines() const {
    return lines_;
  }

 private:
  td::LogInterface *old_;
  int old_verbosity_;
  td::vector<td::string> lines_;
};

// TL in bytes: little-endian numbers, and strings with a length byte and padding
class Bytes {
 public:
  Bytes &i32(td::int32 value) {
    data_.append(reinterpret_cast<const char *>(&value), 4);
    return *this;
  }
  Bytes &str(const td::string &value) {
    CHECK(value.size() < 254);
    data_.push_back(static_cast<char>(value.size()));
    data_ += value;
    while (data_.size() % 4 != 0) {
      data_.push_back('\0');
    }
    return *this;
  }
  td::BufferSlice slice() const {
    return td::BufferSlice(data_);
  }

 private:
  td::string data_;
};

const td::string kText = "a private message text";

td::telegram_api::updates_getChannelDifference make_request() {
  return td::telegram_api::updates_getChannelDifference(
      0, false, td::telegram_api::make_object<td::telegram_api::inputChannel>(5, 6),
      td::telegram_api::make_object<td::telegram_api::channelMessagesFilterEmpty>(), 777, 100);
}

// An answer of a constructor that is not in our schema, followed by a text
td::BufferSlice unknown_answer() {
  return Bytes().i32(0x0badc0de).str(kText).slice();
}

// Nothing of the text, as letters or as a hex dump in either byte order
void check_no_content(const td::string &line) {
  ASSERT_TRUE(line.find("private") == td::string::npos);
  ASSERT_TRUE(line.find("6176697270") == td::string::npos);  // "priva" as hex
  ASSERT_TRUE(line.find("70726976") == td::string::npos);    // "priv" as hex
  ASSERT_TRUE(line.find("76697270") == td::string::npos);    // "priv" as a reversed hex word
}

void check_one_line(const td::string &line) {
  ASSERT_TRUE(!line.empty());
  ASSERT_EQ(line.size() - 1, line.find('\n'));  // only the line's end
}

}  // namespace

TEST(AnswerLog, unknown_constructor_is_one_line_without_content) {
  auto request = make_request();
  auto answer = unknown_answer();
  CapturedLog log;
  auto r = mtproto::parse_answer(request, answer);
  ASSERT_TRUE(r.is_error());
  ASSERT_EQ(500, r.error().code());
  ASSERT_STREQ("Unknown constructor found 0x0badc0de", r.error().message());

  ASSERT_EQ(1u, log.lines().size());
  const auto &line = log.lines()[0];
  check_one_line(line);
  check_no_content(line);
  ASSERT_TRUE(line.find("Can't parse the answer to updates.getChannelDifference: 28 bytes, constructor 0x0badc0de: "
                        "Unknown constructor found 0x0badc0de at byte 4\n") != td::string::npos);
  ASSERT_TRUE(line.find("777") == td::string::npos);  // the request's fields are not logged either
}

TEST(AnswerLog, cut_off_answer_is_one_line) {
  auto request = make_request();
  // updates.channelDifferenceEmpty with flags and no pts
  auto answer = Bytes().i32(td::telegram_api::updates_channelDifferenceEmpty::ID).i32(0).slice();
  CapturedLog log;
  auto r = mtproto::parse_answer(request, answer);
  ASSERT_TRUE(r.is_error());
  ASSERT_STREQ("Not enough data to read", r.error().message());
  ASSERT_EQ(1u, log.lines().size());
  check_one_line(log.lines()[0]);
  ASSERT_TRUE(log.lines()[0].find("Can't parse the answer to updates.getChannelDifference: 8 bytes, "
                                  "constructor 0x3e11affb: Not enough data to read at byte 8\n") != td::string::npos);
}

TEST(AnswerLog, answer_that_parses_logs_nothing) {
  auto request = make_request();
  auto answer = Bytes().i32(td::telegram_api::updates_channelDifferenceEmpty::ID).i32(1).i32(42).slice();
  CapturedLog log;
  auto r = mtproto::answer_to(request, td::Result<td::BufferSlice>(std::move(answer)));
  ASSERT_TRUE(r.is_ok());
  ASSERT_EQ(td::telegram_api::updates_channelDifferenceEmpty::ID, r.ok()->get_id());
  ASSERT_TRUE(log.lines().empty());
}

TEST(AnswerLog, error_reaches_the_caller) {
  auto request = make_request();
  CapturedLog log;
  // as from the network
  auto r = mtproto::answer_to(request, td::Result<td::BufferSlice>(td::Status::Error(420, "FLOOD_WAIT_3")));
  ASSERT_TRUE(r.is_error());
  ASSERT_EQ(420, r.error().code());
  ASSERT_STREQ("FLOOD_WAIT_3", r.error().message());
  ASSERT_TRUE(log.lines().empty());
  // as from the parser, through the same function Client::send uses
  r = mtproto::answer_to(request, td::Result<td::BufferSlice>(unknown_answer()));
  ASSERT_TRUE(r.is_error());
  ASSERT_EQ(500, r.error().code());
  ASSERT_STREQ("Unknown constructor found 0x0badc0de", r.error().message());
  ASSERT_EQ(1u, log.lines().size());
}

TEST(AnswerLog, request_name_has_no_fields) {
  ASSERT_STREQ("updates.getChannelDifference", mtproto::request_name(make_request()));
  ASSERT_STREQ("contacts.resolveUsername",
               mtproto::request_name(td::telegram_api::contacts_resolveUsername(0, "somename", td::string())));
  ASSERT_EQ(0, mtproto::first_constructor(td::Slice("abc")));
}

TEST(AnswerLog, fetch_result_logs_no_dump) {
  auto answer = unknown_answer();
  CapturedLog log;
  auto r = td::fetch_result<td::telegram_api::updates_getChannelDifference>(answer);
  ASSERT_TRUE(r.is_error());
  ASSERT_STREQ("Unknown constructor found 0x0badc0de", r.error().message());
  ASSERT_EQ(1u, log.lines().size());
  check_one_line(log.lines()[0]);
  check_no_content(log.lines()[0]);
  ASSERT_TRUE(log.lines()[0].find("Can't parse: 28 bytes, constructor 0x0badc0de: Unknown constructor found "
                                  "0x0badc0de at byte 4\n") != td::string::npos);
}

TEST(AnswerLog, wrong_utf8_is_logged_by_size_only) {
  auto bytes = Bytes().str(kText + "\xff").slice();
  CapturedLog log;
  td::TlBufferParser parser(&bytes);
  auto text = parser.fetch_string<td::string>();
  parser.fetch_end();
  ASSERT_TRUE(parser.get_error() == nullptr);
  ASSERT_EQ(kText, text);  // the last character is cut off, as before
  ASSERT_TRUE(!log.lines().empty());
  for (auto &line : log.lines()) {
    check_one_line(line);
    check_no_content(line);
  }
  ASSERT_TRUE(log.lines()[0].find("Wrong UTF-8 string of 23 bytes in an answer of 24 bytes\n") != td::string::npos);
}
