//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
// Sign-in by QR code (auth.exportLoginToken), as TDLib's AuthManager does it, as a state machine without a network
// or a clock, so that it is tested offline. AuthManager sends what a step asks for, passes the answers back, and
// tells it when its timeout has expired and when updateLoginToken arrives.
//
// The token is a secret while it lives: nothing here logs it, its link or an answer that holds it.
//
#pragma once

#include "td/utils/buffer.h"
#include "td/utils/common.h"
#include "td/utils/Slice.h"
#include "td/utils/Status.h"

namespace td {

struct QrStep {
  enum class Action : int32 {
    None,          // nothing to do now
    Export,        // send auth.exportLoginToken to the main data centre
    Import,        // send auth.importLoginToken(token) to data centre dc_id
    ShowLink,      // tell the application the link; export again after renew_in seconds
    Wait,          // after an error: export again after renew_in seconds, and tell nothing
    WaitPassword,  // 2FA: if dc_id is not 0, it becomes the main data centre; then the password is asked for
    Ok,            // signed in; if dc_id is not 0, it becomes the main data centre
    Error          // ended: info is a name, ':' and a sentence for a person
  };
  Action action = Action::None;
  int32 dc_id = 0;      // Import: where it goes; WaitPassword and Ok: the new main data centre, or 0
  double renew_in = 0;  // ShowLink and Wait
  string link;          // ShowLink: tg://login?token=<base64url>
  string info;          // Error
  string token;         // Import
};

// tg://login?token= and the token in base64url without padding
string qr_login_link(Slice token);

// The seconds of a flood wait in an error: FLOOD_WAIT_<n> (420), or "Too Many Requests: retry after <n>" (429,
// what NetQueryDelayer gives when a wait is longer than it waits itself); 0 for any other error.
int32 flood_wait_seconds(const Status &error);

class QrLogin {
 public:
  // the first auth.exportLoginToken
  QrStep start();

  // The answer to the request the last step asked for (auth.exportLoginToken or auth.importLoginToken): its bytes or
  // its error. server_time is the server's time now, for the token's expiry.
  QrStep on_answer(Result<BufferSlice> answer, double server_time);

  // the timeout of the last ShowLink or Wait has expired
  QrStep on_timeout();

  // updateLoginToken: the code was scanned; export again at once
  QrStep on_update_login_token();

  // from start() until Ok, WaitPassword or Error
  bool is_active() const {
    return state_ != State::None && state_ != State::Done;
  }

  // a request asked for and not answered yet
  bool is_waiting_for_answer() const {
    return state_ == State::Exporting || state_ == State::Importing;
  }

 private:
  enum class State : int32 { None, Exporting, Importing, Waiting, Done };
  State state_ = State::None;
  // the first export has been answered with a token or a move to another data centre (TDLib: the application's
  // request is answered); errors before it end the sign-in, errors after it are retried
  bool answered_ = false;
  // updateLoginToken came while a request was on its way: export again as soon as it is answered
  bool renew_on_answer_ = false;
  int32 retry_delay_ = 0;
  int32 import_dc_id_ = 0;

  QrStep on_error(const Status &error, const char *request);
  QrStep end(QrStep step);
};

}  // namespace td
