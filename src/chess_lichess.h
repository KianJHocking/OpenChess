#ifndef CHESS_LICHESS_H
#define CHESS_LICHESS_H

#include "chess_bot.h"
#include "lichess_api.h"
#include <atomic>

// Lichess game configuration
struct LichessConfig {
  String apiToken;
};

class ChessLichess : public ChessBot {
 private:
  LichessConfig lichessConfig;
  String currentGameId;
  char myColor; // 'w' or 'b' - the color we play as

  // Last known state from Lichess
  String lastKnownMoves;
  // Track last move we sent to avoid processing it as remote move
  String lastSentMove;

  // Polling state
  unsigned long lastPollTime;
  static const unsigned long POLL_INTERVAL_MS = 500;

  // Remote clock as last reported by Lichess, extrapolated locally between polls.
  // Displayed on each player's back rank: one square per eighth of the initial time.
  struct RemoteClock {
    long long initialMs = 0;      // 0 = game has no clock (unlimited / correspondence)
    long long whiteMs = -1;       // -1 = unknown
    long long blackMs = -1;
    int plyCount = 0;             // Lichess only starts a side's clock after its first move
    char running = ' ';           // colour whose clock is ticking, ' ' if none
    unsigned long syncedAtMs = 0; // millis() when whiteMs/blackMs were last authoritative
  } remoteClock;
  static const int CLOCK_SEGMENTS = 8; // squares per back rank

  char opponentColor() const { return myColor == 'w' ? 'b' : 'w'; }
  bool clockAvailable() const { return remoteClock.initialMs > 0 && remoteClock.whiteMs >= 0 && remoteClock.blackMs >= 0; }
  void syncClockFromState(const LichessGameState& state);
  void switchClockAfterOwnMove();
  long long clockRemainingMs(char color) const;
  int clockSegments(char color, float& lastSegmentFraction) const;
  void updateClockDisplay();

  // Game flow
  void waitForLichessGame();
  void syncBoardWithLichess(const LichessGameState& state);
  void sendMoveToLichess(int fromRow, int fromCol, int toRow, int toCol, char promotion = ' ');

 public:
  ChessLichess(BoardDriver* bd, ChessEngine* ce, WiFiManagerESP32* wm, LichessConfig cfg);
  void begin() override;
  void update() override;
};

#endif // CHESS_LICHESS_H
