//
// mtproto/Client.h — Public API for the stripped MTProto library.
//
// Usage (bot):
//   auto client = mtproto::Client::create({.api_id = 12345, .api_hash = "abc..."});
//   client->auth_with_bot_token("BOT_TOKEN");
//   client->on_update([](auto update) { /* handle updates */ });
//   client->run();
//
// Usage (phone):
//   auto client = mtproto::Client::create({...});
//   client->auth_with_phone("+1234567890");
//   client->on_auth_state([&](int state, auto info) {
//     if (state == 1) { /* WaitCode */ client->submit_auth_code(read_code()); }
//   });
//   client->on_update([](auto update) { /* handle updates */ });
//   client->run();
//
// Usage (QR code):
//   client->auth_with_qr();
//   client->on_auth_state([&](int state, auto info) {
//     if (state == 6) { /* WaitQrCode */ show_qr_code(info); }  // info: tg://login?token=...
//   });
//
// Session persistence: set Options::session_data to previously exported binary.
// After auth, call export_session() from a callback or a tick to get the current
// session for saving. After run() returns, export_session() gives an empty string.
//
// Threads: send() may only be called on the client's thread, which runs every
// callback: auth state, updates, answers and ticks. Use on_tick() for work that
// is not an answer to something.
//
#pragma once

#include "mtproto/Answer.h"

#include "td/telegram/net/NetQuery.h"
#include "td/telegram/telegram_api.h"

#include "td/utils/common.h"
#include "td/utils/Status.h"

#include <functional>
#include <memory>

namespace mtproto {

using td::int32;
using td::string;
using td::tl_object_ptr;

class Client {
 public:
  struct Options {
    int32 api_id = 0;
    string api_hash;
    int32 dc_id = 2;
    bool is_test_dc = false;
    string device_model = "Server";
    string system_version = "1.0";
    string application_version = "1.0";
    string system_language_code = "en";
    string language_code = "en";
    string session_data;  // if non-empty, raw binary session data to restore
    // On updatesTooLong, fetch what was missed with updates.getState and updates.getDifference.
    // If false, updatesTooLong is passed to the update handler like any other update.
    bool sync_on_updates_too_long = true;
    bool use_network = true;  // false: never connect to Telegram (for offline tests)
    // Ask for no updates: every request goes as invokeWithoutUpdates, so Telegram does not subscribe the
    // connection to the account's updates (private messages among them), and whatever is pushed all the same is
    // dropped before it is parsed, without a log line or a count. The update handler is then never called, and
    // sync_on_updates_too_long has nothing to act on. Sign-in by QR code still works: its one update is let through.
    bool without_updates = false;
  };

  // Create a new client instance
  static std::unique_ptr<Client> create(Options options);

  ~Client();
  Client(const Client &) = delete;
  Client &operator=(const Client &) = delete;

  // Authenticate with a bot token (non-interactive)
  void auth_with_bot_token(string bot_token);

  // Authenticate with a phone number (requires code submission)
  void auth_with_phone(string phone_number);

  // Authenticate by a QR code scanned in an official app where the account is signed in (no code to type).
  // The auth state 6 (WaitQrCode) gives the link to show as a QR code, and again with each new token;
  // a 2FA password is asked for with state 4, as for phone auth. Call before run().
  void auth_with_qr();

  // Submit verification code (thread-safe, call from auth state callback)
  void submit_auth_code(string code);

  // Submit 2FA password (thread-safe, call from auth state callback)
  void submit_password(string password);

  // Set handler for incoming server updates
  void on_update(std::function<void(tl_object_ptr<td::telegram_api::Updates>)> handler);

  // Auth state callback: state 0=WaitPhone, 1=WaitCode, 2=Ok, 3=Error, 4=WaitPassword,
  // 5=LoggedOut (the authorization was valid and is lost; info is the reason; sign in anew),
  // 6=WaitQrCode (info is the link tg://login?token=... to show as a QR code; it is a secret, do not log it)
  void on_auth_state(std::function<void(int state, const string &info)> handler);

  // Call handler every interval_seconds on the client's thread, from run() until it ends,
  // also before sign-in; send() and stop() may be called from it. Set before run().
  void on_tick(double interval_seconds, std::function<void()> handler);

  // Export current session as raw binary; call from a callback or a tick.
  // After run() has returned it is empty.
  string export_session();

  // Send a typed MTProto request; callback receives the parsed response. An answer that does not parse gives
  // the parser's error and is logged as one line without its content (mtproto/Answer.h). The request is kept
  // until its answer, for its name in that line.
  template <class T>
  void send(td::telegram_api::object_ptr<T> function,
            std::function<void(td::Result<typename T::ReturnType>)> callback) {
    const T &request = *function;
    send_raw(request, td::PromiseCreator::lambda([function = std::move(function), cb = std::move(callback)](
                                                     td::Result<td::BufferSlice> r_buffer) mutable {
      cb(answer_to(*function, std::move(r_buffer)));
    }));
  }

  // Run the event loop (blocks until stop() is called)
  void run();

  // Stop the event loop
  void stop();

 private:
  struct Impl;
  std::unique_ptr<Impl> impl_;

  explicit Client(Options options);

  // Non-template helper: serializes and dispatches a raw MTProto function
  void send_raw(const td::telegram_api::Function &function, td::Promise<td::BufferSlice> promise);
};

}  // namespace mtproto
