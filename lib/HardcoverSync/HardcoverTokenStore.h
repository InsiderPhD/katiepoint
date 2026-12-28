#pragma once

#include <cstdint>
#include <string>

/**
 * Hardcover.app personal API token, plus the account facts every push needs.
 *
 * The token comes from hardcover.app/account/api and is pasted into the web
 * settings page: it is a JWT several hundred characters long, which the
 * on-device keyboard can't reasonably take. Stored XOR-obfuscated with the
 * device MAC, the same (device-tied, not cryptographic) scheme as BookFusion.
 *
 * The account id is cached so a push doesn't spend a request on `me` every
 * time. It belongs to the token, so changing the token clears it.
 *
 * File: /.crosspoint/hardcover.json
 */
// Whether new highlights are posted as Hardcover quotes, and who can see them.
// Stored by number, and the order of the setting's choices.
enum class HardcoverQuoteMode : uint8_t { Off = 0, OnlyMe, Followers, Everyone };

class HardcoverTokenStore {
 public:
  static HardcoverTokenStore& getInstance() { return instance; }

  HardcoverTokenStore(const HardcoverTokenStore&) = delete;
  HardcoverTokenStore& operator=(const HardcoverTokenStore&) = delete;

  bool saveToFile() const;
  bool loadFromFile();

  // Accepts the token exactly as hardcover.app shows it ("Bearer eyJ..."), with
  // or without the "Bearer " prefix; surrounding whitespace is trimmed. An empty
  // value clears the token. Persists only when the token actually changed.
  void setToken(const std::string& token);
  const std::string& getToken() const { return token; }
  bool hasToken() const { return !token.empty(); }

  // Account cache from the `me` query; userId 0 = not fetched yet.
  int32_t getUserId() const { return userId; }
  uint8_t getPrivacySettingId() const { return privacySettingId; }
  void setAccount(int32_t id, uint8_t privacy);

  // Hardcover Quotes. Kept with the token because the push library
  // needs it. setQuoteMode() also lifts a refusal (below).
  HardcoverQuoteMode getQuoteMode() const { return quoteMode; }
  void setQuoteMode(HardcoverQuoteMode mode);
  // Hardcover does not accept quotes from this key. They then wait until the key
  // or the setting changes, rather than bringing WiFi up for the same answer at
  // every sleep. Progress is not affected.
  bool areQuotesForbidden() const { return quotesForbidden; }
  void setQuotesForbidden(bool forbidden);

 private:
  static HardcoverTokenStore instance;
  HardcoverTokenStore() = default;

  std::string token;
  int32_t userId = 0;
  uint8_t privacySettingId = 1;  // Hardcover's "public"; replaced by the account default
  HardcoverQuoteMode quoteMode = HardcoverQuoteMode::Off;
  bool quotesForbidden = false;
};

#define HC_TOKEN_STORE HardcoverTokenStore::getInstance()
