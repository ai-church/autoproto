//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
// Offline tests of what the sign-in answers mean (td/telegram/AuthAnswers.h): answers written as bytes
// here and parsed the way AuthManager parses them. Nothing signs in.
//
#include "td/telegram/AuthAnswers.h"
#include "td/telegram/AuthManager.h"
#include "td/telegram/Global.h"
#include "td/telegram/MtprotoClient.h"
#include "td/telegram/net/NetQueryCreator.h"
#include "td/telegram/net/NetQuery.h"
#include "td/telegram/telegram_api.h"

#include "td/actor/actor.h"
#include "td/actor/ConcurrentScheduler.h"

#include "td/utils/buffer.h"
#include "td/utils/common.h"
#include "td/utils/Slice.h"
#include "td/utils/Storer.h"
#include "td/utils/tests.h"

#include <cstdio>
#include <cstring>
#include <utility>

namespace {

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

td::telegram_api::object_ptr<td::telegram_api::auth_SentCode> sent_code(const Bytes &bytes) {
  auto r = td::fetch_result<td::telegram_api::auth_sendCode>(bytes.slice());
  CHECK(r.is_ok());
  return r.move_as_ok();
}

td::AuthAnswer answer_for_type(void (*write_type)(Bytes &)) {
  Bytes bytes;
  bytes.i32(td::telegram_api::auth_sentCode::ID).i32(0);
  write_type(bytes);
  bytes.str("hash123");
  auto code = sent_code(bytes);
  return td::on_sent_code(*code);
}

td::string stored(const td::telegram_api::Function &function) {
  auto storer = td::DefaultStorer<td::telegram_api::Function>(function);
  td::string result(storer.size(), '\0');
  storer.store(td::MutableSlice(result).ubegin());
  return result;
}

td::int32 flags_of(const td::string &bytes) {
  td::int32 flags = 0;
  std::memcpy(&flags, bytes.data() + 4, 4);
  return flags;
}

}  // namespace

TEST(AuthAnswers, every_kind_of_code) {
  struct Case {
    void (*write)(Bytes &);
    const char *name;
  };
  Case cases[] = {
      {[](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeApp::ID).i32(5); }, "app"},
      {[](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeSms::ID).i32(5); }, "sms"},
      {[](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeCall::ID).i32(5); }, "call"},
      {[](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeFlashCall::ID).str("123*"); }, "flash_call"},
      {[](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeMissedCall::ID).str("+44").i32(4); }, "missed_call"},
      {[](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeEmailCode::ID).i32(0).str("a**@example.com").i32(6); },
       "email"},
      {[](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeFragmentSms::ID).str("https://fragment").i32(5); },
       "fragment_sms"},
      {[](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeFirebaseSms::ID).i32(0).i32(6); }, "firebase_sms"},
      {[](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeSmsWord::ID).i32(0); }, "sms_word"},
      {[](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeSmsPhrase::ID).i32(0); }, "sms_phrase"},
  };
  for (auto &c : cases) {
    auto answer = answer_for_type(c.write);
    ASSERT_TRUE(answer.result == td::AuthAnswer::Result::WaitCode);
    ASSERT_STREQ(c.name, answer.info);
    ASSERT_STREQ("hash123", answer.phone_code_hash);
    ASSERT_STREQ(c.name, td::auth_code_kind_name(answer.code_kind));
  }
  // the email pattern stays out of info
  auto email = answer_for_type(cases[5].write);
  ASSERT_TRUE(email.code_kind == td::AuthCodeKind::Email);
  ASSERT_TRUE(email.info.find('@') == td::string::npos);
}

TEST(AuthAnswers, email_set_up_required_sends_no_code) {
  auto answer = answer_for_type([](Bytes &b) { b.i32(td::telegram_api::auth_sentCodeTypeSetUpEmailRequired::ID).i32(0); });
  ASSERT_TRUE(answer.result == td::AuthAnswer::Result::Error);
  ASSERT_TRUE(td::begins_with(answer.info, "EMAIL_SETUP_REQUIRED: "));
}

TEST(AuthAnswers, payment_required) {
  Bytes bytes;
  bytes.i32(td::telegram_api::auth_sentCodePaymentRequired::ID)
      .str("product")
      .str("hash")
      .str("support@example.com")
      .str("subject")
      .i32(30)
      .str("EUR")
      .i64(500);
  auto answer = td::on_sent_code(*sent_code(bytes));
  ASSERT_TRUE(answer.result == td::AuthAnswer::Result::Error);
  ASSERT_TRUE(td::begins_with(answer.info, "PAYMENT_REQUIRED: "));
}

TEST(AuthAnswers, sent_code_success) {
  // with an authorization: signed in
  Bytes ok;
  ok.i32(td::telegram_api::auth_sentCodeSuccess::ID)
      .i32(td::telegram_api::auth_authorization::ID)
      .i32(0)
      .i32(td::telegram_api::userEmpty::ID)
      .i64(42);
  auto answer = td::on_sent_code(*sent_code(ok));
  ASSERT_TRUE(answer.result == td::AuthAnswer::Result::Ok);

  // with "sign up required": the number has no account, and that is no success
  Bytes sign_up;
  sign_up.i32(td::telegram_api::auth_sentCodeSuccess::ID)
      .i32(td::telegram_api::auth_authorizationSignUpRequired::ID)
      .i32(0);
  answer = td::on_sent_code(*sent_code(sign_up));
  ASSERT_TRUE(answer.result == td::AuthAnswer::Result::Error);
  ASSERT_TRUE(td::begins_with(answer.info, "SIGN_UP_REQUIRED: "));
}

TEST(AuthAnswers, sign_in_answers) {
  Bytes ok;
  ok.i32(td::telegram_api::auth_authorization::ID).i32(0).i32(td::telegram_api::userEmpty::ID).i64(42);
  auto r_ok = td::fetch_result<td::telegram_api::auth_signIn>(ok.slice());
  ASSERT_TRUE(r_ok.is_ok());
  ASSERT_TRUE(td::on_authorization(*r_ok.ok()).result == td::AuthAnswer::Result::Ok);

  Bytes sign_up;
  sign_up.i32(td::telegram_api::auth_authorizationSignUpRequired::ID).i32(0);
  auto r_sign_up = td::fetch_result<td::telegram_api::auth_signIn>(sign_up.slice());
  ASSERT_TRUE(r_sign_up.is_ok());
  auto answer = td::on_authorization(*r_sign_up.ok());
  ASSERT_TRUE(answer.result == td::AuthAnswer::Result::Error);
  ASSERT_TRUE(td::begins_with(answer.info, "SIGN_UP_REQUIRED: "));
}

TEST(AuthAnswers, email_code_goes_into_email_verification) {
  auto email = td::make_sign_in("+10000000000", "hash", "12345", td::AuthCodeKind::Email);
  ASSERT_TRUE(email->phone_code_.empty());
  ASSERT_TRUE(email->email_verification_ != nullptr);
  ASSERT_EQ(td::telegram_api::emailVerificationCode::ID, email->email_verification_->get_id());
  ASSERT_STREQ("12345",
               static_cast<const td::telegram_api::emailVerificationCode &>(*email->email_verification_).code_);
  // as sent: flags.1 (email_verification) only, no phone_code
  ASSERT_EQ(2, flags_of(stored(*email)));

  auto sms = td::make_sign_in("+10000000000", "hash", "12345", td::AuthCodeKind::Sms);
  ASSERT_STREQ("12345", sms->phone_code_);
  ASSERT_TRUE(sms->email_verification_ == nullptr);
  ASSERT_EQ(1, flags_of(stored(*sms)));
}

TEST(AuthAnswers, sign_in_requests_are_not_logged) {
  ASSERT_TRUE(!td::may_log_request_content(td::telegram_api::auth_signIn::ID));
  ASSERT_TRUE(!td::may_log_request_content(td::telegram_api::auth_sendCode::ID));
  ASSERT_TRUE(!td::may_log_request_content(td::telegram_api::auth_checkPassword::ID));
  ASSERT_TRUE(!td::may_log_request_content(td::telegram_api::auth_importBotAuthorization::ID));
  ASSERT_TRUE(td::may_log_request_content(td::telegram_api::help_getConfig::ID));
  ASSERT_TRUE(td::may_log_request_content(td::telegram_api::updates_getChannelDifference::ID));
}

TEST(AuthAnswers, cut_off_answer_is_an_error) {
  Bytes bytes;
  bytes.i32(td::telegram_api::auth_authorization::ID).i32(0).i32(td::telegram_api::userEmpty::ID);   // no id
  auto r = td::parse_auth_answer<td::telegram_api::auth_signIn>(bytes.slice(), "auth.signIn");
  ASSERT_TRUE(r.is_error());
  ASSERT_STREQ("Can't parse the answer to auth.signIn", r.error().message());
}

// TEMPORARY: three shorter runs before the full one, to find which step makes scheduler.finish() crash in CI
static void tg10_bisect(int steps) {
  std::fprintf(stderr, "TG10 bisect %d: start\n", steps);
  td::ConcurrentScheduler scheduler(0);
  td::MtprotoClient::Options options;
  options.api_id = 1;
  options.api_hash = "0";
  options.use_network = false;
  auto actor = scheduler.create_actor_unsafe<td::MtprotoClient>(0, "MtprotoClient", std::move(options));
  auto *client = actor.get_actor_unsafe();
  client->set_auth_state_callback([](int, const td::string &) {});
  int ticks = 0;
  client->set_tick_handler(0.01, [&, client, steps] {
    if (++ticks != 1) {
      td::Scheduler::instance()->finish();
      return;
    }
    auto *auth = client->auth_manager();
    td::NetQueryCallback *callback = auth;
    (void)callback;
    if (steps == 0) {
      return;   // no sign-in step at all
    }
    auth->set_query_sink([](td::NetQueryPtr query) { query->set_error(td::Status::Error(500, "not sent")); });
    auth->send_code("+10000000000");
    if (steps >= 2) {
      Bytes email;
      email.i32(td::telegram_api::auth_sentCode::ID)
          .i32(0)
          .i32(td::telegram_api::auth_sentCodeTypeEmailCode::ID)
          .i32(0)
          .str("a**@example.com")
          .i32(6)
          .str("hash123");
      auto query = td::G()->net_query_creator().create_unauth(td::telegram_api::help_getConfig());
      query->set_ok(email.slice());
      callback->on_result(std::move(query));
    }
    if (steps >= 3) {
      auth->check_code("111111");
      auto query = td::G()->net_query_creator().create_unauth(td::telegram_api::help_getConfig());
      query->set_error(td::Status::Error(400, "PHONE_CODE_INVALID"));
      callback->on_result(std::move(query));
    }
    auth->set_query_sink(nullptr);
  });
  scheduler.start();
  while (scheduler.run_main(10)) {
  }
  std::fprintf(stderr, "TG10 bisect %d: loop ended\n", steps);
  scheduler.finish();
  std::fprintf(stderr, "TG10 bisect %d: finished\n", steps);
}

TEST(AuthAnswers, a_bisect_0) {
  tg10_bisect(0);
}
TEST(AuthAnswers, a_bisect_1) {
  tg10_bisect(1);
}
TEST(AuthAnswers, a_bisect_2) {
  tg10_bisect(2);
}
TEST(AuthAnswers, a_bisect_3) {
  tg10_bisect(3);
}

// AuthManager on an offline client: its requests go to a sink instead of the network, and the answers are handed
// to it as made-up queries
TEST(AuthAnswers, mistyped_email_code_is_tried_again_as_an_email_code) {
  td::ConcurrentScheduler scheduler(0);
  td::MtprotoClient::Options options;
  options.api_id = 1;
  options.api_hash = "0";
  options.use_network = false;
  auto actor = scheduler.create_actor_unsafe<td::MtprotoClient>(0, "MtprotoClient", std::move(options));
  auto *client = actor.get_actor_unsafe();
  td::vector<std::pair<int, td::string>> states;
  client->set_auth_state_callback([&](int state, const td::string &info) { states.emplace_back(state, info); });

  td::vector<td::int32> sent;            // the tl constructor of every request AuthManager made
  td::int32 second_sign_in_flags = -1;   // the flags of the second auth.signIn as sent
  bool kind_cleared_after_sign_up = false;
  int ticks = 0;
  client->set_tick_handler(0.01, [&, client] {
    if (++ticks != 1) {
      td::Scheduler::instance()->finish();
      return;
    }
    auto *auth = client->auth_manager();
    td::NetQueryCallback *callback = auth;
    auth->set_query_sink([&](td::NetQueryPtr query) {
      sent.push_back(query->tl_constructor());
      if (query->tl_constructor() == td::telegram_api::auth_signIn::ID && sent.size() == 3) {
        auto bytes = query->query().as_slice();
        if (bytes.size() >= 8) {
          std::memcpy(&second_sign_in_flags, bytes.data() + 4, 4);
        }
      }
      query->set_error(td::Status::Error(500, "not sent"));   // dropped: it is answered below
    });
    auto answer = [](td::BufferSlice bytes) {
      auto query = td::G()->net_query_creator().create_unauth(td::telegram_api::help_getConfig());
      query->set_ok(std::move(bytes));
      return query;
    };
    auto fail = [](td::Status error) {
      auto query = td::G()->net_query_creator().create_unauth(td::telegram_api::help_getConfig());
      query->set_error(std::move(error));
      return query;
    };

    auth->send_code("+10000000000");
    Bytes email;
    email.i32(td::telegram_api::auth_sentCode::ID)
        .i32(0)
        .i32(td::telegram_api::auth_sentCodeTypeEmailCode::ID)
        .i32(0)
        .str("a**@example.com")
        .i32(6)
        .str("hash123");
    callback->on_result(answer(email.slice()));
    auth->check_code("111111");
    callback->on_result(fail(td::Status::Error(400, "PHONE_CODE_INVALID")));
    // still waiting for the code: the second try goes into email_verification again
    std::fprintf(stderr, "TG10 step: before second check_code\n");
    auth->check_code("222222");
    std::fprintf(stderr, "TG10 step: after second check_code\n");
    Bytes sign_up;
    sign_up.i32(td::telegram_api::auth_authorizationSignUpRequired::ID).i32(0);
    callback->on_result(answer(sign_up.slice()));
    std::fprintf(stderr, "TG10 step: after sign-up answer\n");
    kind_cleared_after_sign_up = auth->code_kind() == td::AuthCodeKind::Unknown && auth->phone_code_hash().empty();
    auth->set_query_sink(nullptr);
  });

  scheduler.start();
  while (scheduler.run_main(10)) {
  }
  std::fprintf(stderr, "TG10 step: loop ended\n");
  scheduler.finish();
  std::fprintf(stderr, "TG10 step: scheduler finished\n");

  ASSERT_EQ(3u, sent.size());
  ASSERT_EQ(td::telegram_api::auth_sendCode::ID, sent[0]);
  ASSERT_EQ(td::telegram_api::auth_signIn::ID, sent[1]);
  ASSERT_EQ(td::telegram_api::auth_signIn::ID, sent[2]);
  ASSERT_EQ(2, second_sign_in_flags);    // email_verification, no phone_code
  ASSERT_TRUE(kind_cleared_after_sign_up);
  ASSERT_EQ(3u, states.size());
  ASSERT_EQ(1, states[0].first);
  ASSERT_STREQ("email", states[0].second);
  ASSERT_EQ(3, states[1].first);
  ASSERT_STREQ("[Error : 400 : PHONE_CODE_INVALID]", states[1].second);
  ASSERT_EQ(3, states[2].first);
  ASSERT_TRUE(td::begins_with(states[2].second, "SIGN_UP_REQUIRED: "));
  std::fprintf(stderr, "TG10 step: assertions done\n");
}
