//
// Copyright Aliaksei Levin (levlam@telegram.org), Arseny Smirnov (arseny30@gmail.com) 2014-2026
//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
// Offline tests of NetQueryVerifier on made-up queries: it must answer every
// query at once, since autoproto has no application to give it a token.
//
#include "td/telegram/net/NetQuery.h"
#include "td/telegram/net/NetQueryCreator.h"
#include "td/telegram/net/NetQueryVerifier.h"
#include "td/telegram/telegram_api.h"

#include "td/actor/actor.h"
#include "td/actor/ConcurrentScheduler.h"

#include "td/utils/common.h"
#include "td/utils/Promise.h"
#include "td/utils/Status.h"
#include "td/utils/tests.h"

#include <memory>

namespace {

struct Answer {
  td::int32 code = 0;
  td::string message;
};

class VerifierTest final : public td::Actor {
 public:
  VerifierTest(td::NetQueryCreator *creator, td::vector<Answer> *answers, td::vector<td::size_t> *waiting_counts,
               td::string *token_error)
      : creator_(creator), answers_(answers), waiting_counts_(waiting_counts), token_error_(token_error) {
  }

 private:
  td::NetQueryCreator *creator_;
  td::vector<Answer> *answers_;
  td::vector<td::size_t> *waiting_counts_;
  td::string *token_error_;

  td::NetQueryPtr make_query(td::Slice server_error) {
    auto query = creator_->create_unauth(td::telegram_api::help_getConfig());
    query->set_error(td::Status::Error(403, server_error));
    return query;
  }

  void start_up() final {
    auto answers = answers_;
    auto verifier = td::create_actor<td::NetQueryVerifier>(
        "NetQueryVerifier", td::ActorShared<>(), [answers](td::NetQueryPtr query) {
          CHECK(query->is_ready());
          CHECK(query->is_error());
          answers->push_back(Answer{query->error().code(), query->error().message().str()});
        });
    // the calls are synchronous, so each answer is checked right after its call
    auto *actor = verifier.get().get_actor_unsafe();

    actor->verify(make_query("APNS_VERIFY_CHECK_abcd"), "abcd");
    waiting_counts_->push_back(actor->get_waiting_query_count());

    actor->check_recaptcha(make_query("RECAPTCHA_CHECK_signup__key"), "signup", "key");
    waiting_counts_->push_back(actor->get_waiting_query_count());

    actor->verify(make_query("APNS_VERIFY_CHECK_\xff"), "\xff");
    waiting_counts_->push_back(actor->get_waiting_query_count());

    actor->check_recaptcha(make_query("RECAPTCHA_CHECK_\xff__key"), "\xff", "key");
    waiting_counts_->push_back(actor->get_waiting_query_count());

    auto token_error = token_error_;
    actor->set_verification_token(1, "token", td::PromiseCreator::lambda([token_error](td::Result<td::Unit> result) {
                                    *token_error = result.is_error() ? result.error().message().str() : "OK";
                                  }));

    verifier.reset();
    td::Scheduler::instance()->finish();
    stop();
  }
};

}  // namespace

TEST(NetQueryVerifier, answers_at_once) {
  td::NetQueryCreator creator(nullptr);
  td::vector<Answer> answers;
  td::vector<td::size_t> waiting_counts;
  td::string token_error;

  td::ConcurrentScheduler scheduler(0);
  scheduler.create_actor_unsafe<VerifierTest>(0, "VerifierTest", &creator, &answers, &waiting_counts, &token_error)
      .release();
  scheduler.start();
  while (scheduler.run_main(10)) {
  }
  scheduler.finish();

  ASSERT_EQ(4u, answers.size());
  ASSERT_EQ(400, answers[0].code);
  ASSERT_STREQ("VERIFICATION_REQUIRED", answers[0].message);
  ASSERT_EQ(400, answers[1].code);
  ASSERT_STREQ("RECAPTCHA_REQUIRED", answers[1].message);
  ASSERT_EQ(400, answers[2].code);
  ASSERT_STREQ("Invalid verification nonce", answers[2].message);
  ASSERT_EQ(400, answers[3].code);
  ASSERT_STREQ("Invalid reCAPTCHA parameters", answers[3].message);

  ASSERT_EQ(4u, waiting_counts.size());
  for (auto count : waiting_counts) {
    ASSERT_EQ(0u, count);
  }
  ASSERT_STREQ("Verification not found", token_error);
}
