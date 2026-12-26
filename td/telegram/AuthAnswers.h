//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
// What the sign-in answers mean, as pure functions, so that they are tested offline.
//
#pragma once

#include "td/telegram/telegram_api.h"

#include "td/utils/common.h"

namespace td {

// The kind of code the server sent; the name is what the WaitCode callback gets as info.
enum class AuthCodeKind : int32 {
  Unknown,
  App,
  Sms,
  Call,
  FlashCall,
  MissedCall,
  Email,
  FragmentSms,
  FirebaseSms,
  SmsWord,
  SmsPhrase
};

const char *auth_code_kind_name(AuthCodeKind kind);

struct AuthAnswer {
  enum class Result : int32 { WaitCode, Ok, Error };
  Result result = Result::Error;
  // Error: a name, ':' and a sentence for a person, e.g. "SIGN_UP_REQUIRED: ..."; WaitCode: the code kind's name
  string info;
  AuthCodeKind code_kind = AuthCodeKind::Unknown;
  string phone_code_hash;
};

// auth.sendCode's answer
AuthAnswer on_sent_code(telegram_api::auth_SentCode &sent_code);

// the answer of auth.signIn, auth.checkPassword, auth.importBotAuthorization, or auth.sentCodeSuccess's authorization
AuthAnswer on_authorization(const telegram_api::auth_Authorization &authorization);

// auth.signIn for a code of this kind: an email code goes into email_verification, every other one into phone_code
telegram_api::object_ptr<telegram_api::auth_signIn> make_sign_in(const string &phone_number, const string &phone_code_hash,
                                                                 const string &code, AuthCodeKind kind);

// for logs: false for requests that carry a login code, a phone number, a password or a bot token
bool may_log_request_content(int32 function_id);

}  // namespace td
