//
// Distributed under the Boost Software License, Version 1.0. (See accompanying
// file LICENSE_1_0.txt or copy at http://www.boost.org/LICENSE_1_0.txt)
//
// Offline tests of a connection that asks for no updates (td/telegram/net/WithoutUpdates.h): every request goes as
// invokeWithoutUpdates, and a pushed update, a made-up private message among them, is dropped before it is parsed:
// neither its text, nor its sender, nor that it came reaches the log or the application.
//
#include "td/telegram/Global.h"
#include "td/telegram/MtprotoClient.h"
#include "td/telegram/net/NetQueryCreator.h"
#include "td/telegram/net/WithoutUpdates.h"
#include "td/telegram/telegram_api.h"

#include "td/actor/actor.h"
#include "td/actor/ConcurrentScheduler.h"

#include "td/utils/as.h"
#include "td/utils/buffer.h"
#include "td/utils/common.h"
#include "td/utils/logging.h"
#include "td/utils/Slice.h"
#include "td/utils/Status.h"
#include "td/utils/tests.h"

#include <utility>

namespace {

// Keeps every line logged while it lives, at every level
class CapturedLog final : public td::LogInterface {
 public:
  CapturedLog() : old_(td::log_interface), old_verbosity_(GET_VERBOSITY_LEVEL()) {
    td::log_interface = this;
    SET_VERBOSITY_LEVEL(VERBOSITY_NAME(DEBUG));
  }
  CapturedLog(const CapturedLog &) = delete;
  CapturedLog &operator=(const CapturedLog &) = delete;
  CapturedLog(CapturedLog &&) = delete;
  CapturedLog &operator=(CapturedLog &&) = delete;
  ~CapturedLog() final {
    SET_VERBOSITY_LEVEL(old_verbosity_);
    td::log_interface = old_;
  }

  void do_append(int /*log_level*/, td::CSlice slice) final {
    lines_.push_back(slice.str());
  }

  const td::vector<td::string> &lines() const {
    return lines_;
  }

 private:
  td::LogInterface *old_;
  int old_verbosity_;
  td::vector<td::string> lines_;
};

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

// made up: no such message, sender or account exists
const td::string kText = "made-up private text 7c41e";
const td::int64 kSender = 918273645546372819;

// updateShortMessage#313bc7f8 flags:# id:int user_id:long message:string pts:int pts_count:int date:int
td::BufferSlice private_message() {
  return Bytes()
      .i32(td::telegram_api::updateShortMessage::ID)
      .i32(0)
      .i32(4242)
      .i64(kSender)
      .str(kText)
      .i32(77)
      .i32(1)
      .i32(1767225600)
      .slice();
}

td::BufferSlice login_token() {
  return Bytes().i32(td::telegram_api::updateShort::ID).i32(td::telegram_api::updateLoginToken::ID).i32(1).slice();
}

void check_no_trace(const CapturedLog &log) {
  for (auto &line : log.lines()) {
    ASSERT_TRUE(line.find(kText) == td::string::npos);
    ASSERT_TRUE(line.find(td::to_string(kSender)) == td::string::npos);
    ASSERT_TRUE(line.find("pdate") == td::string::npos);  // "update", "Update": not even that one came
  }
  ASSERT_TRUE(log.lines().empty());
}

}  // namespace

TEST(WithoutUpdates, a_private_message_is_parsed_without_the_option) {
  // the made-up packet is a real update: without the option it parses, text and sender
  auto packet = private_message();
  bool dropped = true;
  auto updates = td::fetch_pushed_update(packet, false, dropped);
  ASSERT_FALSE(dropped);
  ASSERT_TRUE(updates != nullptr);
  ASSERT_EQ(td::telegram_api::updateShortMessage::ID, updates->get_id());
  auto &message = static_cast<const td::telegram_api::updateShortMessage &>(*updates);
  ASSERT_EQ(kText, message.message_);
  ASSERT_EQ(kSender, message.user_id_);
}

TEST(WithoutUpdates, a_private_message_is_dropped_unread_and_unlogged) {
  CapturedLog log;
  auto packet = private_message();
  bool dropped = false;
  auto updates = td::fetch_pushed_update(packet, true, dropped);
  ASSERT_TRUE(dropped);
  ASSERT_TRUE(updates == nullptr);
  // a packet that would not parse is dropped as silently: nothing is read of it to find out
  auto broken = Bytes().i32(0x0badc0de).str(kText).slice();
  updates = td::fetch_pushed_update(broken, true, dropped);
  ASSERT_TRUE(dropped);
  ASSERT_TRUE(updates == nullptr);
  check_no_trace(log);
}

TEST(WithoutUpdates, only_the_login_token_is_let_through) {
  ASSERT_TRUE(td::parse_pushed_update(login_token().as_slice(), true));
  ASSERT_FALSE(td::parse_pushed_update(private_message().as_slice(), true));
  ASSERT_FALSE(td::parse_pushed_update(Bytes().i32(td::telegram_api::updatesTooLong::ID).slice().as_slice(), true));
  ASSERT_FALSE(td::parse_pushed_update(
      Bytes().i32(td::telegram_api::updateShort::ID).i32(td::telegram_api::updateConfig::ID).i32(1).slice().as_slice(),
      true));
  ASSERT_FALSE(td::parse_pushed_update(td::Slice(), true));
  ASSERT_FALSE(td::parse_pushed_update(td::Slice("\xc1\xde\xd4\x78", 4), true));  // updateShort cut off
  ASSERT_TRUE(td::parse_pushed_update(private_message().as_slice(), false));
  ASSERT_TRUE(td::parse_pushed_update(td::Slice(), false));
}

namespace {

// runs an offline MtprotoClient; in its first tick, on_tick gets the client (in the Global's context)
template <class F>
void with_offline_client(bool without_updates, F on_tick, td::vector<td::int32> &handled) {
  td::ConcurrentScheduler scheduler(3);
  td::MtprotoClient::Options options;
  options.api_id = 1;
  options.api_hash = "0";
  options.use_network = false;
  options.without_updates = without_updates;
  auto actor = scheduler.create_actor_unsafe<td::MtprotoClient>(0, "MtprotoClient", std::move(options));
  auto *client = actor.get_actor_unsafe();
  client->set_update_handler([&](td::tl_object_ptr<td::telegram_api::Updates> updates) {
    handled.push_back(updates == nullptr ? 0 : updates->get_id());
  });
  int ticks = 0;
  client->set_tick_handler(0.01, [&, client] {
    ticks++;
    if (ticks == 1) {
      on_tick(client);
    } else if (ticks == 3) {
      td::Scheduler::instance()->finish();
    }
  });
  scheduler.start();
  while (scheduler.run_main(10)) {
  }
  scheduler.finish();
  ASSERT_EQ(3, ticks);
}

td::tl_object_ptr<td::telegram_api::Updates> parsed_private_message() {
  auto packet = private_message();
  bool dropped = true;
  return td::fetch_pushed_update(packet, false, dropped);
}

td::tl_object_ptr<td::telegram_api::Updates> parsed_login_token() {
  auto packet = login_token();
  bool dropped = true;
  return td::fetch_pushed_update(packet, false, dropped);
}

}  // namespace

TEST(WithoutUpdates, the_handler_never_sees_an_update) {
  // without the option: the private message and the empty updates of a new key reach the handler
  td::vector<td::int32> handled;
  with_offline_client(false, [](td::MtprotoClient *client) {
    client->auth_manager()->set_authorized();
    client->on_update(parsed_private_message(), 0);
    client->on_update(td::telegram_api::make_object<td::telegram_api::updates>(), 0);
  }, handled);
  ASSERT_EQ(2u, handled.size());
  ASSERT_EQ(td::telegram_api::updateShortMessage::ID, handled[0]);

  // with it: neither, and nothing about them is logged; the login token still goes on
  handled.clear();
  td::vector<td::string> lines;
  with_offline_client(true, [&lines](td::MtprotoClient *client) {
    client->auth_manager()->set_authorized();
    {
      CapturedLog log;
      client->on_update(parsed_private_message(), 0);
      client->on_update(td::telegram_api::make_object<td::telegram_api::updates>(), 0);
      client->on_update(td::telegram_api::make_object<td::telegram_api::updatesTooLong>(), 0);
      lines = log.lines();
    }
    client->on_update(parsed_login_token(), 0);
  }, handled);
  for (auto &line : lines) {  // other threads may log meanwhile: nothing of these updates
    ASSERT_TRUE(line.find("pdate") == td::string::npos);
    ASSERT_TRUE(line.find(kText) == td::string::npos);
  }
  ASSERT_EQ(1u, handled.size());
  ASSERT_EQ(td::telegram_api::updateShort::ID, handled[0]);
}

TEST(WithoutUpdates, every_request_goes_wrapped) {
  td::vector<td::int32> handled;
  td::vector<td::string> plain, wrapped;
  auto make = [](td::vector<td::string> &out) {
    return [&out](td::MtprotoClient *) {
      auto keep = [&out](td::NetQueryPtr query) {
        out.push_back(query->query().as_slice().str());
        query->set_error(td::Status::Error(500, "not sent"));
      };
      keep(td::G()->net_query_creator().create(td::telegram_api::help_getConfig()));
      keep(td::G()->net_query_creator().create_unauth(td::telegram_api::help_getNearestDc()));
    };
  };
  with_offline_client(false, make(plain), handled);
  with_offline_client(true, make(wrapped), handled);
  ASSERT_EQ(2u, plain.size());
  ASSERT_EQ(2u, wrapped.size());
  for (size_t i = 0; i < 2; i++) {
    ASSERT_EQ(plain[i].size() + 4, wrapped[i].size());
    ASSERT_EQ(td::INVOKE_WITHOUT_UPDATES_ID, td::as<td::int32>(wrapped[i].data()));
    ASSERT_EQ(plain[i], wrapped[i].substr(4));
  }
  ASSERT_EQ(td::telegram_api::help_getConfig::ID, td::as<td::int32>(plain[0].data()));
  ASSERT_TRUE(td::wrap_without_updates(td::telegram_api::updates_getChannelDifference::ID));
  ASSERT_TRUE(td::wrap_without_updates(td::telegram_api::auth_logOut::ID));
  ASSERT_FALSE(td::wrap_without_updates(td::telegram_api::auth_bindTempAuthKey::ID));
}
