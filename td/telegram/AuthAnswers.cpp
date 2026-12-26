//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
#include "td/telegram/AuthAnswers.h"

#include "td/utils/SliceBuilder.h"

namespace td {

const char *auth_code_kind_name(AuthCodeKind kind) {
  switch (kind) {
    case AuthCodeKind::App:
      return "app";
    case AuthCodeKind::Sms:
      return "sms";
    case AuthCodeKind::Call:
      return "call";
    case AuthCodeKind::FlashCall:
      return "flash_call";
    case AuthCodeKind::MissedCall:
      return "missed_call";
    case AuthCodeKind::Email:
      return "email";
    case AuthCodeKind::FragmentSms:
      return "fragment_sms";
    case AuthCodeKind::FirebaseSms:
      return "firebase_sms";
    case AuthCodeKind::SmsWord:
      return "sms_word";
    case AuthCodeKind::SmsPhrase:
      return "sms_phrase";
    default:
      return "unknown";
  }
}

static AuthAnswer error(const char *name, const char *sentence) {
  AuthAnswer answer;
  answer.result = AuthAnswer::Result::Error;
  answer.info = PSTRING() << name << ": " << sentence;
  return answer;
}

AuthAnswer on_authorization(const telegram_api::auth_Authorization &authorization) {
  if (authorization.get_id() == telegram_api::auth_authorizationSignUpRequired::ID) {
    return error("SIGN_UP_REQUIRED",
                 "this phone number has no Telegram account; sign up in an official app first (autoproto does not register)");
  }
  AuthAnswer answer;
  answer.result = AuthAnswer::Result::Ok;
  return answer;
}

AuthAnswer on_sent_code(telegram_api::auth_SentCode &sent_code) {
  switch (sent_code.get_id()) {
    case telegram_api::auth_sentCodeSuccess::ID: {
      auto &success = static_cast<telegram_api::auth_sentCodeSuccess &>(sent_code);
      if (success.authorization_ == nullptr) {
        return error("UNEXPECTED_ANSWER", "auth.sentCodeSuccess without an authorization");
      }
      return on_authorization(*success.authorization_);
    }
    case telegram_api::auth_sentCodePaymentRequired::ID:
      return error("PAYMENT_REQUIRED",
                   "Telegram asks for a payment before it sends a code to this number; autoproto cannot pay");
    case telegram_api::auth_sentCode::ID:
      break;
    default:
      return error("UNEXPECTED_ANSWER", "an answer to auth.sendCode that autoproto does not know");
  }
  auto &sent = static_cast<telegram_api::auth_sentCode &>(sent_code);
  AuthAnswer answer;
  answer.result = AuthAnswer::Result::WaitCode;
  answer.phone_code_hash = sent.phone_code_hash_;
  if (sent.type_ == nullptr) {
    answer.info = auth_code_kind_name(AuthCodeKind::Unknown);
    return answer;
  }
  switch (sent.type_->get_id()) {
    case telegram_api::auth_sentCodeTypeApp::ID:
      answer.code_kind = AuthCodeKind::App;
      break;
    case telegram_api::auth_sentCodeTypeSms::ID:
      answer.code_kind = AuthCodeKind::Sms;
      break;
    case telegram_api::auth_sentCodeTypeCall::ID:
      answer.code_kind = AuthCodeKind::Call;
      break;
    case telegram_api::auth_sentCodeTypeFlashCall::ID:
      answer.code_kind = AuthCodeKind::FlashCall;
      break;
    case telegram_api::auth_sentCodeTypeMissedCall::ID:
      answer.code_kind = AuthCodeKind::MissedCall;
      break;
    case telegram_api::auth_sentCodeTypeEmailCode::ID:
      answer.code_kind = AuthCodeKind::Email;
      break;
    case telegram_api::auth_sentCodeTypeFragmentSms::ID:
      answer.code_kind = AuthCodeKind::FragmentSms;
      break;
    case telegram_api::auth_sentCodeTypeFirebaseSms::ID:
      answer.code_kind = AuthCodeKind::FirebaseSms;
      break;
    case telegram_api::auth_sentCodeTypeSmsWord::ID:
      answer.code_kind = AuthCodeKind::SmsWord;
      break;
    case telegram_api::auth_sentCodeTypeSmsPhrase::ID:
      answer.code_kind = AuthCodeKind::SmsPhrase;
      break;
    case telegram_api::auth_sentCodeTypeSetUpEmailRequired::ID:
      // no code was sent at all
      return error("EMAIL_SETUP_REQUIRED",
                   "Telegram wants a login email set up for this account before it sends a code; set it up in an "
                   "official app first (autoproto does not set it)");
    default:
      break;
  }
  answer.info = auth_code_kind_name(answer.code_kind);
  return answer;
}

telegram_api::object_ptr<telegram_api::auth_signIn> make_sign_in(const string &phone_number, const string &phone_code_hash,
                                                                 const string &code, AuthCodeKind kind) {
  if (kind == AuthCodeKind::Email) {
    // flags.0 (phone_code) is set by content when stored, so it stays out
    return telegram_api::make_object<telegram_api::auth_signIn>(
        0, phone_number, phone_code_hash, string(), telegram_api::make_object<telegram_api::emailVerificationCode>(code));
  }
  return telegram_api::make_object<telegram_api::auth_signIn>(0, phone_number, phone_code_hash, code, nullptr);
}

bool may_log_request_content(int32 function_id) {
  // every auth.* function (generated from layer 238): the generated to_string hides phone_code, password,
  // api_hash and bot_auth_token, but not phone_number, phone_code_hash or emailVerificationCode.code
  switch (function_id) {
    case telegram_api::auth_acceptLoginToken::ID:
    case telegram_api::auth_bindTempAuthKey::ID:
    case telegram_api::auth_cancelCode::ID:
    case telegram_api::auth_cancelWebTokenAuthorization::ID:
    case telegram_api::auth_checkPaidAuth::ID:
    case telegram_api::auth_checkPassword::ID:
    case telegram_api::auth_checkRecoveryPassword::ID:
    case telegram_api::auth_dropTempAuthKeys::ID:
    case telegram_api::auth_exportAuthorization::ID:
    case telegram_api::auth_exportLoginToken::ID:
    case telegram_api::auth_finishFirebasePnvLogin::ID:
    case telegram_api::auth_finishPasskeyLogin::ID:
    case telegram_api::auth_firebasePnvSignUp::ID:
    case telegram_api::auth_importAuthorization::ID:
    case telegram_api::auth_importBotAuthorization::ID:
    case telegram_api::auth_importLoginToken::ID:
    case telegram_api::auth_importWebTokenAuthorization::ID:
    case telegram_api::auth_initFirebasePnvLogin::ID:
    case telegram_api::auth_initPasskeyLogin::ID:
    case telegram_api::auth_logOut::ID:
    case telegram_api::auth_recoverPassword::ID:
    case telegram_api::auth_reportMissingCode::ID:
    case telegram_api::auth_requestFirebaseSms::ID:
    case telegram_api::auth_requestPasswordRecovery::ID:
    case telegram_api::auth_resendCode::ID:
    case telegram_api::auth_resetAuthorizations::ID:
    case telegram_api::auth_resetLoginEmail::ID:
    case telegram_api::auth_sendCode::ID:
    case telegram_api::auth_signIn::ID:
    case telegram_api::auth_signUp::ID:
      return false;
    default:
      return true;
  }
}

}  // namespace td
