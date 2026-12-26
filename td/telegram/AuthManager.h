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

  // Mark as already authorized (used when restoring a valid session)
  void set_authorized();

  const string &phone_code_hash() const {
    return phone_code_hash_;
  }

  // the auth.signIn that check_code sends for this code: by the kind of the code that was sent
  telegram_api::object_ptr<telegram_api::auth_signIn> sign_in_request(const string &code) const;
  AuthCodeKind code_kind() const {
    return code_kind_;
  }

  // for offline tests: the requests go to sink instead of the network, and the test answers them by on_result
  void set_query_sink(std::function<void(NetQueryPtr)> sink) {
    query_sink_ = std::move(sink);
  }

  // Auth state callback
  // LoggedOut: the authorization was valid and is lost; info is the reason
  enum class AuthState { WaitPhoneNumber, WaitCode, Ok, Error, WaitPassword, LoggedOut };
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
    Ok,
    LoggingOut,
    DestroyingKeys,
    Closing
  } state_ = State::None;

  enum class NetQueryType : int32 { None, BotAuthentication, SendCode, SignIn, GetPassword, CheckPassword };

  ActorShared<> parent_;
  int32 api_id_;
  string api_hash_;
  string bot_token_;
  string phone_number_;
  string phone_code_hash_;
  AuthCodeKind code_kind_ = AuthCodeKind::Unknown;
  string pending_password_;
  bool is_bot_ = false;
  uint64 query_id_ = 0;
  uint64 net_query_id_ = 0;
  NetQueryType net_query_type_ = NetQueryType::None;
  AuthStateCallback auth_state_callback_;
  std::function<void(NetQueryPtr)> query_sink_;

  void on_result(NetQueryPtr net_query) final;
  void start_up() final;
  void tear_down() final;
  void timeout_expired() final;
  void send_query(NetQueryPtr query);
  void notify_state(AuthState state, const string &info = {});
  void on_authorization_answer(Result<telegram_api::object_ptr<telegram_api::auth_Authorization>> r_authorization,
                               State state_on_error);
};

}  // namespace td
