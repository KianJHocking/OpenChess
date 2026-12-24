#ifndef LICHESS_API_H
#define LICHESS_API_H

#include <Arduino.h>

// Lichess API Configuration
#define LICHESS_API_HOST "lichess.org"
#define LICHESS_API_PORT 443

// Lichess game state
struct LichessGameState {
  String gameId;
  String fen;
  String lastMove; // UCI format (e.g., "e2e4")
  bool isMyTurn;
  char myColor; // 'w' or 'b'
  bool gameStarted;
  bool gameEnded;
  String winner; // "white", "black", "draw", or empty if ongoing
  String status; // "started", "mate", "resign", "stalemate", etc.
  int plyCount = 0; // Number of half-moves played so far

  // Clock as reported by Lichess, all in milliseconds.
  // clockInitialMs is 0 for games without a clock (unlimited / correspondence);
  // whiteTimeMs / blackTimeMs are -1 when the event carried no clock times.
  long long clockInitialMs = 0;
  long long whiteTimeMs = -1;
  long long blackTimeMs = -1;
};

// Lichess game event types
enum class LichessEventType {
  GAME_START,
  GAME_FINISH,
  CHALLENGE,
  CHALLENGE_CANCELED,
  CHALLENGE_DECLINED,
  UNKNOWN
};

// Lichess event structure
struct LichessEvent {
  LichessEventType type;
  String gameId;
  String fen;
  String speed; // "bullet", "blitz", "rapid", "classical", "correspondence"
  char myColor; // 'w' or 'b'
};

class LichessAPI {
 public:
  // Set the API token (Personal Access Token)
  static void setToken(const String& token);
  static String getToken();
  static bool hasToken();

  // Account verification
  static bool verifyToken(String& username);

  // Stream events to find new games
  // Returns true if a new game event was found. Games matching ignoreGameId are skipped
  // (e.g. a game Lichess already refused to serve through the Board API).
  static bool pollForGameEvent(LichessEvent& event, const String& ignoreGameId = "");

  // Stream game state (for ongoing game updates)
  // Returns true if there's new state data. If Lichess refuses the stream with a 4xx
  // (e.g. "This game cannot be played with the Board API") the error body is stored in
  // rejectReason so callers can tell a permanent refusal from a transient failure.
  static bool pollGameStream(const String& gameId, LichessGameState& state, String* rejectReason = nullptr);

  // Make a move in the current game
  // move: UCI format (e.g., "e2e4", "e7e8q" for promotion)
  static bool makeMove(const String& gameId, const String& move);

  // Resign the game
  static bool resignGame(const String& gameId);

 private:
  static String apiToken;
  // Perform a single HTTPS request against the Lichess REST API (not for streaming endpoints).
  // Returns the HTTP status code, or a negative HTTPClient error code on transport failure.
  // responseBody receives the decoded body (chunked / Content-Length handled by HTTPClient).
  static int makeHttpRequest(const String& method, const String& path, String& responseBody, const String& requestBody = "");
  static bool parseGameFullEvent(const String& json, LichessGameState& state);
  static bool parseGameStateEvent(const String& json, LichessGameState& state);
};

#endif // LICHESS_API_H
