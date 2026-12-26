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

#include "td/utils/buffer.h"
#include "td/utils/common.h"
#include "td/utils/format.h"
#include "td/utils/logging.h"
#include "td/utils/SliceBuilder.h"
#include "td/utils/Status.h"
#include "td/utils/tl_parsers.h"

#include <cstring>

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

// Parses the answer to a sign-in request. Unlike fetch_result, a failure logs only the request's name, the
// answer's size and its first constructor: the answer can hold the user's phone number.
template <class T>
Result<typename T::ReturnType> parse_auth_answer(const BufferSlice &answer, const char *name) {
  TlBufferParser parser(&answer);
  auto result = T::fetch_result(parser);
  parser.fetch_end();
  if (parser.get_error() != nullptr) {
    int32 constructor = 0;
    if (answer.size() >= 4) {
      std::memcpy(&constructor, answer.as_slice().data(), 4);
    }
    LOG(ERROR) << "Can't parse the answer to " << name << ": " << answer.size() << " bytes, constructor "
               << format::as_hex(constructor);
    return Status::Error(500, PSLICE() << "Can't parse the answer to " << name);
  }
  return std::move(result);
}

// What sign-in remembers between auth.sendCode and auth.signIn. auth.sendCode starts afresh; a code sent is kept
// with its kind; a wrong code (a server error to auth.signIn) keeps it, so that the next try goes the same way;
// one of the named errors (PAYMENT_REQUIRED, SIGN_UP_REQUIRED, EMAIL_SETUP_REQUIRED) clears it.
class AuthCodeState {
 public:
  void reset() {
    phone_code_hash_.clear();
    kind_ = AuthCodeKind::Unknown;
  }

  void on_sent_code(const AuthAnswer &answer) {
    if (answer.result != AuthAnswer::Result::WaitCode) {
      return reset();
    }
    phone_code_hash_ = answer.phone_code_hash;
    kind_ = answer.code_kind;
  }

  void on_named_error() {
    reset();
  }

  telegram_api::object_ptr<telegram_api::auth_signIn> sign_in(const string &phone_number, const string &code) const {
    return make_sign_in(phone_number, phone_code_hash_, code, kind_);
  }

  const string &phone_code_hash() const {
    return phone_code_hash_;
  }
  AuthCodeKind kind() const {
    return kind_;
  }

 private:
  string phone_code_hash_;
  AuthCodeKind kind_ = AuthCodeKind::Unknown;
};

// for logs: an auth.* request by its name only (it can carry a phone number, a code hash or an email code),
// any other one in full
string request_for_log(const telegram_api::Function &function);

}  // namespace td
