//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
// Stripped AuthManager – bot and phone authentication for MTProto layer.
//
#pragma once

#include "td/telegram/net/NetActor.h"
#include "td/telegram/AuthAnswers.h"
#include "td/telegram/net/NetQuery.h"
#include "td/telegram/QrLogin.h"

#include "td/actor/actor.h"

#include "td/utils/common.h"
#include "td/utils/Status.h"

#include <functional>
#include <string>

namespace td {

class AuthManager final : public NetActor {
 public:
  AuthManager(int32 api_id, const string &api_hash, ActorShared<> parent);

  bool is_bot() const {
    return is_bot_ || net_query_type_ == NetQueryType::BotAuthentication;
  }

  bool is_authorized() const;
  bool was_authorized() const;

  void check_bot_token(uint64 query_id, string bot_token);

  // Phone-based auth
  void send_code(string phone_number);
  void check_code(string code);
  void check_password(string password);

  // QR-code auth: auth.exportLoginToken, renewed until the code is scanned in an app where the account is signed in
  void request_qr_code();
  // updateLoginToken, also when the application has no update handler
  void on_update_login_token();

  // Mark as already authorized (used when restoring a valid session)
  void set_authorized();

  const string &phone_code_hash() const {
    return code_state_.phone_code_hash();
  }

  // Auth state callback
  // LoggedOut: the authorization was valid and is lost; info is the reason
  // WaitQrCode: info is the link tg://login?token=... to show as a QR code; sent again with each new token
  enum class AuthState { WaitPhoneNumber, WaitCode, Ok, Error, WaitPassword, LoggedOut, WaitQrCode };
  using AuthStateCallback = std::function<void(AuthState, const string &)>;
  void set_auth_state_callback(AuthStateCallback callback) {
    auth_state_callback_ = std::move(callback);
  }

  void on_authorization_lost(string source);
  void on_closing(bool destroy_flag);

 private:
  enum class State : int32 {
    None,
    WaitPhoneNumber,
    WaitCode,
    WaitPassword,
    WaitQrCode,
    Ok,
    LoggingOut,
    DestroyingKeys,
    Closing
  } state_ = State::None;

  enum class NetQueryType : int32 {
    None,
    BotAuthentication,
    SendCode,
    SignIn,
    GetPassword,
    CheckPassword,
    ExportLoginToken,
    ImportLoginToken
  };

  ActorShared<> parent_;
  int32 api_id_;
  string api_hash_;
  string bot_token_;
  string phone_number_;
  AuthCodeState code_state_;
  string pending_password_;
  bool is_bot_ = false;
  uint64 query_id_ = 0;
  uint64 net_query_id_ = 0;
  NetQueryType net_query_type_ = NetQueryType::None;
  AuthStateCallback auth_state_callback_;
  QrLogin qr_login_;

  void on_result(NetQueryPtr net_query) final;
  void start_up() final;
  void tear_down() final;
  void timeout_expired() final;
  void notify_state(AuthState state, const string &info = {});
  void do_qr_step(QrStep step);
  void on_authorization_answer(Result<telegram_api::object_ptr<telegram_api::auth_Authorization>> r_authorization,
                               State state_on_error);
};

}  // namespace td
