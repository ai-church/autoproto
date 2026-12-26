//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
#include "td/telegram/QrLogin.h"

#include "td/telegram/AuthAnswers.h"
#include "td/telegram/net/DcId.h"
#include "td/telegram/telegram_api.h"

#include "td/utils/base64.h"
#include "td/utils/logging.h"
#include "td/utils/misc.h"
#include "td/utils/SliceBuilder.h"

#include <algorithm>
#include <type_traits>

namespace td {

string qr_login_link(Slice token) {
  // base64url_encode writes no padding
  return PSTRING() << "tg://login?token=" << base64url_encode(token);
}

int32 flood_wait_seconds(const Status &error) {
  if (error.is_ok()) {
    return 0;
  }
  auto message = error.message();
  if (error.code() == 420 && begins_with(message, "FLOOD_WAIT_")) {
    return std::max(to_integer<int32>(message.substr(11)), 1);
  }
  const string retry_after = "retry after ";
  auto pos = message.str().find(retry_after);
  if (error.code() == 429 && pos != string::npos) {
    return std::max(to_integer<int32>(message.substr(pos + retry_after.size())), 1);
  }
  return 0;
}

static bool is_error_name(Slice message) {
  if (message.empty()) {
    return false;
  }
  for (auto c : message) {
    if (!(('A' <= c && c <= 'Z') || ('0' <= c && c <= '9') || c == '_')) {
      return false;
    }
  }
  return true;
}

static QrStep error_step(string info) {
  QrStep step;
  step.action = QrStep::Action::Error;
  step.info = std::move(info);
  return step;
}

QrStep QrLogin::end(QrStep step) {
  state_ = State::Done;
  renew_on_answer_ = false;
  import_dc_id_ = 0;
  return step;
}

QrStep QrLogin::start() {
  state_ = State::Exporting;
  answered_ = false;
  renew_on_answer_ = false;
  retry_delay_ = 0;
  import_dc_id_ = 0;
  QrStep step;
  step.action = QrStep::Action::Export;
  return step;
}

QrStep QrLogin::on_error(const Status &error, const char *request) {
  auto flood_wait = flood_wait_seconds(error);
  if (!answered_) {
    // as TDLib: an error to the first export goes to the application, and the sign-in ends
    if (flood_wait > 0) {
      return end(error_step(PSTRING() << "FLOOD_WAIT: Telegram asks to wait " << flood_wait
                                      << " s before the next sign-in by QR code"));
    }
    if (error.code() == 500 && begins_with(error.message(), "UNEXPECTED_ANSWER")) {
      return end(error_step(PSTRING() << "UNEXPECTED_ANSWER: an answer to " << request
                                      << " that autoproto does not know"));
    }
    if (is_error_name(error.message())) {
      return end(error_step(PSTRING() << error.message() << ": " << request << " failed with error " << error.code()));
    }
    return end(error_step(PSTRING() << "QR_LOGIN_FAILED: " << request << " failed with error " << error.code()
                                    << " (" << error.message() << ")"));
  }
  // as TDLib: later errors are retried after 1, 2, 4 ... 60 s; a flood wait is waited out in full
  import_dc_id_ = 0;
  renew_on_answer_ = false;
  retry_delay_ = clamp(2 * retry_delay_, 1, 60);
  state_ = State::Waiting;
  QrStep step;
  step.action = QrStep::Action::Wait;
  step.renew_in = std::max(retry_delay_, flood_wait);
  return step;
}

QrStep QrLogin::on_answer(Result<BufferSlice> answer, double server_time) {
  if (!is_waiting_for_answer()) {
    return QrStep();
  }
  bool is_import = state_ == State::Importing;
  const char *request = is_import ? "auth.importLoginToken" : "auth.exportLoginToken";

  if (answer.is_error()) {
    auto error = answer.move_as_error();
    if (error.code() == 401 && error.message() == "SESSION_PASSWORD_NEEDED") {
      // the password goes to the data centre that has the sign-in
      QrStep step;
      step.action = QrStep::Action::WaitPassword;
      step.dc_id = is_import ? import_dc_id_ : 0;
      return end(std::move(step));
    }
    return on_error(error, request);
  }

  // both requests have the same answer; parse_auth_answer logs no byte of it
  static_assert(std::is_same<telegram_api::auth_importLoginToken::ReturnType,
                             telegram_api::auth_exportLoginToken::ReturnType>::value,
                "");
  auto r_login_token = parse_auth_answer<telegram_api::auth_exportLoginToken>(answer.ok(), request);
  if (r_login_token.is_error()) {
    return on_error(Status::Error(500, "UNEXPECTED_ANSWER"), request);
  }
  auto login_token = r_login_token.move_as_ok();
  switch (login_token->get_id()) {
    case telegram_api::auth_loginToken::ID: {
      auto &token = static_cast<telegram_api::auth_loginToken &>(*login_token);
      answered_ = true;
      retry_delay_ = 0;
      import_dc_id_ = 0;
      state_ = State::Waiting;
      QrStep step;
      step.action = QrStep::Action::ShowLink;
      step.link = qr_login_link(token.token_.as_slice());
      step.renew_in = renew_on_answer_ ? 0.0 : std::max(token.expires_ - server_time, 1.0);
      renew_on_answer_ = false;
      LOG(INFO) << "QR code login token received, renewed in " << step.renew_in << " s";
      return step;
    }
    case telegram_api::auth_loginTokenMigrateTo::ID: {
      auto &token = static_cast<telegram_api::auth_loginTokenMigrateTo &>(*login_token);
      if (!DcId::is_valid(token.dc_id_)) {
        LOG(ERROR) << "QR code login: moved to a wrong data centre " << token.dc_id_;
        return on_error(Status::Error(500, "UNEXPECTED_ANSWER"), request);
      }
      LOG(INFO) << "QR code login moves to data centre " << token.dc_id_;
      answered_ = true;
      retry_delay_ = 0;
      renew_on_answer_ = false;
      import_dc_id_ = token.dc_id_;
      state_ = State::Importing;
      QrStep step;
      step.action = QrStep::Action::Import;
      step.dc_id = token.dc_id_;
      step.token = token.token_.as_slice().str();
      return step;
    }
    case telegram_api::auth_loginTokenSuccess::ID: {
      auto &success = static_cast<telegram_api::auth_loginTokenSuccess &>(*login_token);
      if (success.authorization_ == nullptr) {
        return end(error_step("UNEXPECTED_ANSWER: auth.loginTokenSuccess without an authorization"));
      }
      auto auth_answer = on_authorization(*success.authorization_);
      if (auth_answer.result != AuthAnswer::Result::Ok) {
        return end(error_step(std::move(auth_answer.info)));
      }
      QrStep step;
      step.action = QrStep::Action::Ok;
      step.dc_id = is_import ? import_dc_id_ : 0;
      return end(std::move(step));
    }
    default:
      return on_error(Status::Error(500, "UNEXPECTED_ANSWER"), request);
  }
}

QrStep QrLogin::on_timeout() {
  if (state_ != State::Waiting) {
    return QrStep();
  }
  state_ = State::Exporting;
  QrStep step;
  step.action = QrStep::Action::Export;
  return step;
}

QrStep QrLogin::on_update_login_token() {
  if (is_waiting_for_answer()) {
    renew_on_answer_ = true;
    return QrStep();
  }
  return on_timeout();
}

}  // namespace td
