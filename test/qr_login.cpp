//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
// Offline tests of sign-in by QR code (td/telegram/QrLogin.h): answers written as bytes here and passed to the
// state machine the way AuthManager passes them. Nothing signs in.
//
#include "td/telegram/AuthAnswers.h"
#include "td/telegram/QrLogin.h"
#include "td/telegram/telegram_api.h"

#include "td/utils/base64.h"
#include "td/utils/buffer.h"
#include "td/utils/common.h"
#include "td/utils/logging.h"
#include "td/utils/misc.h"
#include "td/utils/Slice.h"
#include "td/utils/Status.h"
#include "td/utils/tests.h"

namespace {

using Action = td::QrStep::Action;

// TL in bytes: little-endian numbers, and strings with a length byte and padding
class Bytes {
 public:
  Bytes &i32(td::int32 value) {
    data_.append(reinterpret_cast<const char *>(&value), 4);
    return *this;
  }
  Bytes &i64(td::int64 value) {
    data_.append(reinterpret_cast<const char *>(&value), 8);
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

constexpr double NOW = 1800000000.0;

// base64url of these is "-_-_": both characters that differ from base64, and no padding
const td::string TOKEN_1("\xfb\xff\xbf", 3);
const td::string TOKEN_2 = "second-token-0123456789";
const td::string TOKEN_DC = "token-for-another-dc-abcdef";

td::Result<td::BufferSlice> login_token(const td::string &token, td::int32 expires) {
  Bytes bytes;
  bytes.i32(td::telegram_api::auth_loginToken::ID).i32(expires).str(token);
  return bytes.slice();
}

td::Result<td::BufferSlice> migrate_to(td::int32 dc_id, const td::string &token) {
  Bytes bytes;
  bytes.i32(td::telegram_api::auth_loginTokenMigrateTo::ID).i32(dc_id).str(token);
  return bytes.slice();
}

td::Result<td::BufferSlice> success() {
  Bytes bytes;
  bytes.i32(td::telegram_api::auth_loginTokenSuccess::ID)
      .i32(td::telegram_api::auth_authorization::ID)
      .i32(0)
      .i32(td::telegram_api::userEmpty::ID)
      .i64(42);
  return bytes.slice();
}

td::Result<td::BufferSlice> error(int code, td::Slice message) {
  return td::Status::Error(code, message);
}

td::Result<td::BufferSlice> password_needed() {
  return error(401, "SESSION_PASSWORD_NEEDED");
}

// a login token shown: the state machine waits for the scan or the expiry
td::QrLogin shown() {
  td::QrLogin qr;
  auto export_step = qr.start();
  auto show_step = qr.on_answer(login_token(TOKEN_1, static_cast<td::int32>(NOW) + 30), NOW);
  CHECK(export_step.action == Action::Export);
  CHECK(show_step.action == Action::ShowLink);
  return qr;
}

}  // namespace

TEST(QrLogin, link_is_base64url_without_padding) {
  ASSERT_STREQ("tg://login?token=-_-_", td::qr_login_link(TOKEN_1));
  ASSERT_STREQ("tg://login?token=YQ", td::qr_login_link("a"));
  ASSERT_STREQ("tg://login?token=YWI", td::qr_login_link("ab"));
  auto link = td::qr_login_link(TOKEN_2);
  ASSERT_TRUE(td::begins_with(link, "tg://login?token="));
  auto decoded = td::base64url_decode(link.substr(17));
  ASSERT_TRUE(decoded.is_ok());
  ASSERT_STREQ(TOKEN_2, decoded.ok());
}

TEST(QrLogin, token_is_shown_and_renewed_at_expiry) {
  td::QrLogin qr;
  ASSERT_TRUE(!qr.is_active());
  auto step = qr.start();
  ASSERT_TRUE(step.action == Action::Export);
  ASSERT_TRUE(qr.is_active());
  ASSERT_TRUE(qr.is_waiting_for_answer());

  step = qr.on_answer(login_token(TOKEN_1, static_cast<td::int32>(NOW) + 30), NOW);
  ASSERT_TRUE(step.action == Action::ShowLink);
  ASSERT_STREQ("tg://login?token=-_-_", step.link);
  ASSERT_EQ(30.0, step.renew_in);
  ASSERT_TRUE(!qr.is_waiting_for_answer());

  // the token expires: a new one, with a new link
  step = qr.on_timeout();
  ASSERT_TRUE(step.action == Action::Export);
  step = qr.on_answer(login_token(TOKEN_2, static_cast<td::int32>(NOW) + 60), NOW + 30);
  ASSERT_TRUE(step.action == Action::ShowLink);
  ASSERT_STREQ(td::qr_login_link(TOKEN_2), step.link);
  ASSERT_EQ(30.0, step.renew_in);

  // a token that has expired by the server's clock is renewed after 1 s, not at once
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
  step = qr.on_answer(login_token(TOKEN_1, static_cast<td::int32>(NOW)), NOW + 5);
  ASSERT_TRUE(step.action == Action::ShowLink);
  ASSERT_EQ(1.0, step.renew_in);

  // a timeout while a request is on its way does nothing
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
  ASSERT_TRUE(qr.on_timeout().action == Action::None);
}

TEST(QrLogin, update_login_token_exports_at_once) {
  auto qr = shown();
  auto step = qr.on_update_login_token();
  ASSERT_TRUE(step.action == Action::Export);
  step = qr.on_answer(success(), NOW);
  ASSERT_TRUE(step.action == Action::Ok);
  ASSERT_EQ(0, step.dc_id);
  ASSERT_TRUE(!qr.is_active());

  // after the end, nothing more
  ASSERT_TRUE(qr.on_update_login_token().action == Action::None);
  ASSERT_TRUE(qr.on_timeout().action == Action::None);
  ASSERT_TRUE(qr.on_answer(success(), NOW).action == Action::None);
}

TEST(QrLogin, update_login_token_during_a_request_renews_after_its_answer) {
  auto qr = shown();
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
  // scanned while the renewal is on its way: no second request at the same time
  ASSERT_TRUE(qr.on_update_login_token().action == Action::None);
  auto step = qr.on_answer(login_token(TOKEN_2, static_cast<td::int32>(NOW) + 30), NOW);
  ASSERT_TRUE(step.action == Action::ShowLink);
  ASSERT_EQ(0.0, step.renew_in);
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
  ASSERT_TRUE(qr.on_answer(success(), NOW).action == Action::Ok);
}

TEST(QrLogin, migrate_to_then_success) {
  auto qr = shown();
  ASSERT_TRUE(qr.on_update_login_token().action == Action::Export);
  auto step = qr.on_answer(migrate_to(4, TOKEN_DC), NOW);
  ASSERT_TRUE(step.action == Action::Import);
  ASSERT_EQ(4, step.dc_id);
  ASSERT_STREQ(TOKEN_DC, step.token);
  ASSERT_TRUE(qr.is_waiting_for_answer());

  // the import's success makes data centre 4 the main one
  step = qr.on_answer(success(), NOW);
  ASSERT_TRUE(step.action == Action::Ok);
  ASSERT_EQ(4, step.dc_id);
  ASSERT_TRUE(!qr.is_active());
}

TEST(QrLogin, migrate_to_on_the_first_export) {
  td::QrLogin qr;
  qr.start();
  auto step = qr.on_answer(migrate_to(5, TOKEN_DC), NOW);
  ASSERT_TRUE(step.action == Action::Import);
  ASSERT_EQ(5, step.dc_id);
  // the import answers with a token of its own: shown, and the main data centre stays
  step = qr.on_answer(login_token(TOKEN_2, static_cast<td::int32>(NOW) + 30), NOW);
  ASSERT_TRUE(step.action == Action::ShowLink);
  ASSERT_EQ(0, step.dc_id);
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
  step = qr.on_answer(success(), NOW);
  ASSERT_TRUE(step.action == Action::Ok);
  ASSERT_EQ(0, step.dc_id);
}

TEST(QrLogin, password_needed_on_export) {
  auto qr = shown();
  ASSERT_TRUE(qr.on_update_login_token().action == Action::Export);
  auto step = qr.on_answer(password_needed(), NOW);
  ASSERT_TRUE(step.action == Action::WaitPassword);
  ASSERT_EQ(0, step.dc_id);  // the password goes to the main data centre as it is
  ASSERT_TRUE(!qr.is_active());
  // no renewal after it
  ASSERT_TRUE(qr.on_timeout().action == Action::None);
  ASSERT_TRUE(qr.on_update_login_token().action == Action::None);

  // also on the very first export
  td::QrLogin first;
  first.start();
  ASSERT_TRUE(first.on_answer(password_needed(), NOW).action == Action::WaitPassword);
}

TEST(QrLogin, password_needed_on_import) {
  auto qr = shown();
  ASSERT_TRUE(qr.on_update_login_token().action == Action::Export);
  ASSERT_TRUE(qr.on_answer(migrate_to(4, TOKEN_DC), NOW).action == Action::Import);
  auto step = qr.on_answer(password_needed(), NOW);
  ASSERT_TRUE(step.action == Action::WaitPassword);
  ASSERT_EQ(4, step.dc_id);  // the password goes to data centre 4, which becomes the main one
  ASSERT_TRUE(!qr.is_active());
}

TEST(QrLogin, flood_wait) {
  ASSERT_EQ(120, td::flood_wait_seconds(td::Status::Error(429, "Too Many Requests: retry after 120")));
  ASSERT_EQ(35, td::flood_wait_seconds(td::Status::Error(420, "FLOOD_WAIT_35")));
  ASSERT_EQ(0, td::flood_wait_seconds(td::Status::Error(400, "API_ID_INVALID")));
  ASSERT_EQ(0, td::flood_wait_seconds(td::Status::OK()));

  // on the first export: the sign-in ends with a named error
  td::QrLogin first;
  first.start();
  auto step = first.on_answer(error(429, "Too Many Requests: retry after 120"), NOW);
  ASSERT_TRUE(step.action == Action::Error);
  ASSERT_TRUE(td::begins_with(step.info, "FLOOD_WAIT: "));
  ASSERT_TRUE(step.info.find("120") != td::string::npos);
  ASSERT_TRUE(!first.is_active());

  // on a renewal: the wait is waited out in full, then a new export
  auto qr = shown();
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
  step = qr.on_answer(error(420, "FLOOD_WAIT_100"), NOW);
  ASSERT_TRUE(step.action == Action::Wait);
  ASSERT_EQ(100.0, step.renew_in);
  ASSERT_TRUE(qr.is_active());
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
}

TEST(QrLogin, renewal_errors_back_off_and_never_loop_tightly) {
  auto qr = shown();
  double expected[] = {1, 2, 4, 8, 16, 32, 60, 60, 60};
  for (auto delay : expected) {
    ASSERT_TRUE(qr.on_timeout().action == Action::Export);
    auto step = qr.on_answer(error(500, "INTERNAL"), NOW);
    ASSERT_TRUE(step.action == Action::Wait);
    ASSERT_EQ(delay, step.renew_in);
    // nothing is sent before the wait ends: an update while waiting starts the one export
    ASSERT_TRUE(!qr.is_waiting_for_answer());
  }
  // a token resets the delay
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
  ASSERT_TRUE(qr.on_answer(login_token(TOKEN_2, static_cast<td::int32>(NOW) + 30), NOW).action == Action::ShowLink);
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
  auto step = qr.on_answer(error(-1, "Connection closed"), NOW);
  ASSERT_TRUE(step.action == Action::Wait);
  ASSERT_EQ(1.0, step.renew_in);

  // an import that fails is retried by a new export after the delay
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
  ASSERT_TRUE(qr.on_answer(migrate_to(4, TOKEN_DC), NOW).action == Action::Import);
  step = qr.on_answer(error(400, "AUTH_TOKEN_EXPIRED"), NOW);
  ASSERT_TRUE(step.action == Action::Wait);
  ASSERT_TRUE(qr.on_timeout().action == Action::Export);
  // and a later success does not move to data centre 4
  step = qr.on_answer(success(), NOW);
  ASSERT_TRUE(step.action == Action::Ok);
  ASSERT_EQ(0, step.dc_id);
}

TEST(QrLogin, error_on_the_first_export_is_named) {
  td::QrLogin qr;
  qr.start();
  auto step = qr.on_answer(error(400, "API_ID_INVALID"), NOW);
  ASSERT_TRUE(step.action == Action::Error);
  ASSERT_TRUE(td::begins_with(step.info, "API_ID_INVALID: auth.exportLoginToken"));

  td::QrLogin network;
  network.start();
  step = network.on_answer(error(-1, "Connection closed"), NOW);
  ASSERT_TRUE(step.action == Action::Error);
  ASSERT_TRUE(td::begins_with(step.info, "QR_LOGIN_FAILED: "));
}

TEST(QrLogin, unknown_answer) {
  Bytes unknown;
  unknown.i32(0x12345678).i32(30).str(TOKEN_1);

  // to the first export: a named error
  td::QrLogin qr;
  qr.start();
  auto step = qr.on_answer(unknown.slice(), NOW);
  ASSERT_TRUE(step.action == Action::Error);
  ASSERT_TRUE(td::begins_with(step.info, "UNEXPECTED_ANSWER: "));

  // a move to a data centre that does not exist is no better
  td::QrLogin wrong_dc;
  wrong_dc.start();
  step = wrong_dc.on_answer(migrate_to(0, TOKEN_DC), NOW);
  ASSERT_TRUE(step.action == Action::Error);
  ASSERT_TRUE(td::begins_with(step.info, "UNEXPECTED_ANSWER: "));

  // to a renewal: retried after a delay, as any error
  auto shown_qr = shown();
  ASSERT_TRUE(shown_qr.on_timeout().action == Action::Export);
  step = shown_qr.on_answer(unknown.slice(), NOW);
  ASSERT_TRUE(step.action == Action::Wait);
  ASSERT_EQ(1.0, step.renew_in);

  // success that is no sign-in (sign up required) ends with that name
  Bytes sign_up;
  sign_up.i32(td::telegram_api::auth_loginTokenSuccess::ID)
      .i32(td::telegram_api::auth_authorizationSignUpRequired::ID)
      .i32(0);
  auto qr2 = shown();
  ASSERT_TRUE(qr2.on_update_login_token().action == Action::Export);
  step = qr2.on_answer(sign_up.slice(), NOW);
  ASSERT_TRUE(step.action == Action::Error);
  ASSERT_TRUE(td::begins_with(step.info, "SIGN_UP_REQUIRED: "));
}

namespace {

class CaptureLog final : public td::LogInterface {
 public:
  void do_append(int log_level, td::CSlice slice) final {
    text_ += slice.str();
  }
  const td::string &text() const {
    return text_;
  }

 private:
  td::string text_;
};

bool holds(const td::string &text, const td::string &token) {
  return text.find(token) != td::string::npos || text.find(td::base64url_encode(token)) != td::string::npos ||
         text.find(td::hex_encode(token)) != td::string::npos;
}

}  // namespace

TEST(QrLogin, log_holds_no_token) {
  CaptureLog capture;
  auto old_interface = td::log_interface;
  auto old_verbosity = GET_VERBOSITY_LEVEL();
  td::log_interface = &capture;
  SET_VERBOSITY_LEVEL(VERBOSITY_NAME(NEVER));

  // a whole sign-in: token, renewal, scan, move to another data centre, 2FA
  td::QrLogin qr;
  qr.start();
  auto first = qr.on_answer(login_token(TOKEN_1, static_cast<td::int32>(NOW) + 30), NOW);
  qr.on_timeout();
  auto second = qr.on_answer(login_token(TOKEN_2, static_cast<td::int32>(NOW) + 30), NOW);
  qr.on_update_login_token();
  auto import = qr.on_answer(migrate_to(4, TOKEN_DC), NOW);
  qr.on_answer(password_needed(), NOW);

  // answers that cannot be parsed are logged by size and constructor only
  Bytes cut_off;
  cut_off.i32(td::telegram_api::auth_loginToken::ID).i32(static_cast<td::int32>(NOW) + 30).str(TOKEN_2);
  auto cut = cut_off.slice();
  td::QrLogin qr2;
  qr2.start();
  qr2.on_answer(td::BufferSlice(cut.as_slice().substr(0, cut.size() - 4)), NOW);
  Bytes unknown;
  unknown.i32(0x12345678).i32(30).str(TOKEN_1);
  td::QrLogin qr3;
  qr3.start();
  qr3.on_answer(unknown.slice(), NOW);

  // the requests are logged by name: auth.importLoginToken carries a token
  auto import_text = td::request_for_log(td::telegram_api::auth_importLoginToken(td::BufferSlice(TOKEN_DC)));
  auto export_text = td::request_for_log(td::telegram_api::auth_exportLoginToken(1, "hash", {}));
  LOG(INFO) << "Create query " << import_text << ' ' << export_text;

  td::log_interface = old_interface;
  SET_VERBOSITY_LEVEL(old_verbosity);

  ASSERT_STREQ("auth.importLoginToken", import_text);
  ASSERT_STREQ("auth.exportLoginToken", export_text);
  // what was asked for carried the tokens, so the test saw them
  ASSERT_STREQ(td::qr_login_link(TOKEN_1), first.link);
  ASSERT_STREQ(td::qr_login_link(TOKEN_2), second.link);
  ASSERT_STREQ(TOKEN_DC, import.token);
  // something was logged, and no token, link or encoding of one
  ASSERT_TRUE(capture.text().find("QR code login") != td::string::npos);
  ASSERT_TRUE(!holds(capture.text(), TOKEN_1));
  ASSERT_TRUE(!holds(capture.text(), TOKEN_2));
  ASSERT_TRUE(!holds(capture.text(), TOKEN_DC));
  ASSERT_TRUE(capture.text().find("tg://login") == td::string::npos);
}
