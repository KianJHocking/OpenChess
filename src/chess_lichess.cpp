#include "chess_lichess.h"
#include "chess_utils.h"
#include "led_colors.h"
#include "web_logger.h"
#include "wifi_manager_esp32.h"
#include <Arduino.h>

// Dummy BotConfig for parent constructor (not used in Lichess mode)
static BotConfig dummyBotConfig = {StockfishSettings::medium(), false};

ChessLichess::ChessLichess(BoardDriver* bd, ChessEngine* ce, WiFiManagerESP32* wm, LichessConfig cfg)
    : ChessBot(bd, ce, wm, nullptr, dummyBotConfig),
      lichessConfig(cfg),
      currentGameId(""),
      myColor('w'),
      lastKnownMoves(""),
      lastSentMove(""),
      lastPollTime(0) {}

void ChessLichess::begin() {
  webLog.println("=== Starting Lichess Mode ===");

  if (!wifiManager->ensureConnected()) {
    webLog.println("Failed to connect to WiFi. Lichess mode unavailable.");
    boardDriver->flashBoardAnimation(LedColors::Red);
    gameOver = true;
    return;
  }

  if (lichessConfig.apiToken.length() == 0) {
    webLog.println("No Lichess API token configured!");
    webLog.println("Please set your Lichess API token via the web interface.");
    boardDriver->flashBoardAnimation(LedColors::Red);
    gameOver = true;
    return;
  }

  String username;
  LichessAPI::setToken(lichessConfig.apiToken);
  if (!LichessAPI::verifyToken(username)) {
    webLog.println("Invalid Lichess API token!");
    boardDriver->flashBoardAnimation(LedColors::Red);
    gameOver = true;
    return;
  }

  webLog.println("Logged in as: " + username);
  webLog.println("Waiting for a Lichess game to start...");
  webLog.println("Start a game on lichess.org or accept a challenge!");
  webLog.println("====================================");

  waitForLichessGame();
}

void ChessLichess::waitForLichessGame() {
  webLog.println("Searching for active Lichess games...");
  std::atomic<bool>* stopAnimation = boardDriver->startWaitingAnimation();
  LichessEvent event;
  LichessGameState state;
  String rejectedGameId;
  bool gotFullState = false;
  while (!gameOver) {
    event.type = LichessEventType::UNKNOWN;
    if (!LichessAPI::pollForGameEvent(event, rejectedGameId) || event.type != LichessEventType::GAME_START) {
      delay(2000);
      continue;
    }

    // Get full game state. Lichess refuses games the Board API cannot play (e.g. bullet,
    // or blitz from the lobby) with a 4xx here - better to find out before the board is set up.
    state.myColor = event.myColor;
    state.gameId = event.gameId;
    state.fen = event.fen; // Use FEN from initial event as fallback
    String rejectReason;
    gotFullState = LichessAPI::pollGameStream(event.gameId, state, &rejectReason);
    if (!gotFullState && rejectReason.length() > 0) {
      webLog.printf("Lichess refused game %s (%s): %s\n", event.gameId.c_str(), event.speed.c_str(), rejectReason.c_str());
      webLog.println("Board API games must be Rapid, Classical or Correspondence (Blitz only vs AI or by direct challenge).");
      webLog.println("Waiting for a compatible game...");
      rejectedGameId = event.gameId;
      delay(2000);
      continue;
    }
    break;
  }
  if (stopAnimation) stopAnimation->store(true);
  currentGameId = event.gameId;
  myColor = event.myColor;

  webLog.println("=== Game Found! ===");
  webLog.println("Game ID: " + currentGameId);
  webLog.printf("Playing as: %s\n", myColor == 'w' ? "White" : "Black");

  if (gotFullState) {
    webLog.println("Got full game state from stream");
    syncClockFromState(state);
  } else {
    // Fallback: Use data from the initial event
    webLog.println("Warning: Could not get full game state, using initial event data");
    state.gameStarted = true;
    state.gameEnded = false;
    state.lastMove = "";
    // Determine turn from FEN (6th field) or assume White starts
    if (event.fen.length() > 0) {
      int spaceCount = 0;
      for (size_t i = 0; i < event.fen.length(); i++) {
        if (event.fen[i] == ' ') spaceCount++;
        if (spaceCount == 1) {
          state.isMyTurn = (event.fen[i + 1] == 'w' && myColor == 'w') || (event.fen[i + 1] == 'b' && myColor == 'b');
          break;
        }
      }
    } else {
      state.isMyTurn = (myColor == 'w'); // White moves first
    }
  }

  // Sync the board with the current game state
  syncBoardWithLichess(state);

  // Wait for board setup with the current position
  waitForBoardSetup(board);

  webLog.println("Board synchronized! Game starting...");
  wifiManager->updateBoardState(currentFEN(), ChessUtils::evaluatePosition(board));
}

void ChessLichess::syncBoardWithLichess(const LichessGameState& state) {
  initializeBoard();

  myColor = state.myColor;
  currentGameId = state.gameId;

  // If FEN is provided, use it directly
  if (state.fen.length() > 0 && state.fen != "startpos")
    setBoardStateFromFEN(state.fen);
  else
    webLog.println("No FEN provided, assuming starting position");

  lastKnownMoves = "";
  currentTurn = state.isMyTurn ? myColor : (myColor == 'w' ? 'b' : 'w');

  webLog.printf("My color: %s, Is my turn: %s\n", myColor == 'w' ? "White" : "Black", state.isMyTurn ? "Yes" : "No");
}

void ChessLichess::update() {
  if (gameOver)
    return;

  boardDriver->readSensors();

  // Check for physical resign/draw gesture (both kings lifted)
  if (checkPhysicalResignOrDraw()) return;

  int fromRow, fromCol, toRow, toCol;
  char promotion = ' ';

  if ((currentTurn == myColor) && tryPlayerMove(myColor, fromRow, fromCol, toRow, toCol)) {
    // Player's turn - handle physical move
    // Check if this will be a promotion BEFORE applyMove modifies the board
    bool isPromotion = chessEngine->isPawnPromotion(board[fromRow][fromCol], toRow);
    // Promotion is handled inside applyMove: if web client is connected, it waits for user choice, otherwise it defaults to queen.
    applyMove(fromRow, fromCol, toRow, toCol);
    // After applyMove, retrieve the actual promotion piece used
    if (isPromotion)
      promotion = tolower(board[toRow][toCol]);
    updateGameStatus();
    wifiManager->updateBoardState(currentFEN(), ChessUtils::evaluatePosition(board));
    // Then send move to Lichess (blocking)
    sendMoveToLichess(fromRow, fromCol, toRow, toCol, promotion);
    boardDriver->updateSensorPrev();
  }

  // Start thinking animation when it's remote player's turn and not already running.
  // With a clock available the opponent's ticking back rank is the indicator instead
  // (the animation breathes on the corner squares, which the clock rows use).
  if (currentTurn != myColor && stopAnimation == nullptr && !gameOver && !clockAvailable())
    stopAnimation = boardDriver->startThinkingAnimation();

  updateClockDisplay();

  // Polling interval check
  if ((currentTurn == myColor) || millis() - lastPollTime < POLL_INTERVAL_MS) {
    boardDriver->updateSensorPrev();
    return;
  }
  lastPollTime = millis();

  // Remote player's turn - poll Lichess for updates
  LichessGameState state;
  state.myColor = myColor;
  state.gameId = currentGameId;
  if (LichessAPI::pollGameStream(currentGameId, state)) {
    syncClockFromState(state);
    if (state.gameEnded) {
      webLog.println("Game ended! Status: " + state.status);
      if (state.winner.length() > 0)
        webLog.println("Winner: " + state.winner);
      if (stopAnimation) {
        stopAnimation->store(true);
        stopAnimation = nullptr;
      }
      if (state.status == "draw" || state.status == "stalemate" || state.winner == "draw")
        boardDriver->fireworkAnimation(LedColors::Cyan);
      else
        boardDriver->fireworkAnimation(ChessUtils::colorLed((state.winner == "white") ? 'w' : 'b'));
      gameOver = true;
      return;
    }
    // Check if there's a new move
    if (state.lastMove.length() > 0 && state.lastMove != lastKnownMoves) {
      lastKnownMoves = state.lastMove;
      // Skip if this is the move we just sent (avoid processing our own move)
      if (state.lastMove == lastSentMove) {
        webLog.println("Skipping own move echo: " + state.lastMove);
      } else {
        webLog.println("Lichess move received: " + state.lastMove);
        if (ChessUtils::parseUCIMove(state.lastMove, fromRow, fromCol, toRow, toCol, promotion)) {
          if (stopAnimation) {
            stopAnimation->store(true);
            stopAnimation = nullptr;
          }
          webLog.printf("Lichess UCI move: %s = (%d,%d) -> (%d,%d)%s%c\n", state.lastMove.c_str(), fromRow, fromCol, toRow, toCol, promotion == ' ' ? "" : " Promotion to: ", promotion);
          applyMove(fromRow, fromCol, toRow, toCol, promotion, true);
          updateGameStatus();
          wifiManager->updateBoardState(currentFEN(), ChessUtils::evaluatePosition(board));
        } else {
          webLog.println("Failed to parse Lichess UCI move: " + state.lastMove);
        }
      }
    }
  }
  boardDriver->updateSensorPrev();
}

void ChessLichess::sendMoveToLichess(int fromRow, int fromCol, int toRow, int toCol, char promotion) {
  String uciMove = ChessUtils::toUCIMove(fromRow, fromCol, toRow, toCol, promotion);
  webLog.println("Sending move to Lichess: " + uciMove);

  // Track this move so we don't process it as a remote move when it echoes back
  lastSentMove = uciMove;

  // Retry up to 3 times if sending fails
  const int maxRetries = 3;
  int attempt = 0;
  bool sent = false;
  while (attempt < maxRetries && !sent) {
    if (LichessAPI::makeMove(currentGameId, uciMove)) {
      sent = true;
      switchClockAfterOwnMove();
      break;
    } else {
      webLog.printf("ERROR: Failed to send move to Lichess! Attempt %d/%d\n", attempt + 1, maxRetries);
      delay(500);
      attempt++;
    }
  }
  if (!sent) {
    gameOver = true;
    webLog.println("ERROR: All attempts to send move to Lichess failed, ending game!");
    boardDriver->flashBoardAnimation(LedColors::Red);
    lastSentMove = "";
  }
}

// ===== Remote clock display =====

void ChessLichess::syncClockFromState(const LichessGameState& state) {
  if (state.clockInitialMs > 0) remoteClock.initialMs = state.clockInitialMs;
  if (state.whiteTimeMs < 0 || state.blackTimeMs < 0) return; // event carried no clock times
  remoteClock.whiteMs = state.whiteTimeMs;
  remoteClock.blackMs = state.blackTimeMs;
  remoteClock.plyCount = state.plyCount;
  // Lichess gives each side its first move for free, so nothing ticks before ply 3
  bool ticking = state.plyCount >= 2 && !state.gameEnded;
  remoteClock.running = ticking ? (state.isMyTurn ? myColor : opponentColor()) : ' ';
  remoteClock.syncedAtMs = millis();
}

// Our move was accepted: freeze our clock where the extrapolation got to and start the
// opponent's. The next poll replaces these estimates with Lichess's authoritative values.
void ChessLichess::switchClockAfterOwnMove() {
  if (!clockAvailable()) return;
  long long mine = clockRemainingMs(myColor);
  if (myColor == 'w')
    remoteClock.whiteMs = mine;
  else
    remoteClock.blackMs = mine;
  remoteClock.plyCount++;
  remoteClock.running = remoteClock.plyCount >= 2 ? opponentColor() : ' ';
  remoteClock.syncedAtMs = millis();
}

long long ChessLichess::clockRemainingMs(char color) const {
  long long ms = (color == 'w') ? remoteClock.whiteMs : remoteClock.blackMs;
  if (remoteClock.running == color) ms -= (long long)(millis() - remoteClock.syncedAtMs);
  return ms < 0 ? 0 : ms;
}

// Number of lit squares for a colour, plus how much of the last (partially used) eighth is
// still left, in (0, 1]. Rounds up so any time left lights a square; increments can push the
// total above the initial time, which simply shows a full rank.
int ChessLichess::clockSegments(char color, float& lastSegmentFraction) const {
  lastSegmentFraction = 0.0f;
  long long perSegmentMs = remoteClock.initialMs / CLOCK_SEGMENTS;
  long long remaining = clockRemainingMs(color);
  if (perSegmentMs <= 0 || remaining <= 0) return 0;
  long long segments = (remaining + perSegmentMs - 1) / perSegmentMs;
  if (segments > CLOCK_SEGMENTS) {
    lastSegmentFraction = 1.0f;
    return CLOCK_SEGMENTS;
  }
  lastSegmentFraction = (float)(remaining - (segments - 1) * perSegmentMs) / (float)perSegmentMs;
  return (int)segments;
}

// Colour of the last lit square: fades with the share of its eighth that is still left.
// Squared so the visible fade roughly tracks the eye's logarithmic response to LED output
// (gamma ~2); the floor keeps the square clearly lit until its time is really gone.
static LedRGB clockSegmentColor(float remainingFraction) {
  static const float MIN_SCALE = 0.08f;
  float scale = MIN_SCALE + (1.0f - MIN_SCALE) * remainingFraction * remainingFraction;
  return LedRGB{(uint8_t)(LedColors::Yellow.r * scale + 0.5f), (uint8_t)(LedColors::Yellow.g * scale + 0.5f), (uint8_t)(LedColors::Yellow.b * scale + 0.5f)};
}

// Draw both clocks on the back ranks while the board is idle. A lifted or misplaced piece
// hides them so move/setup lighting is never mixed with the clock, and animations keep
// priority because the strip is only touched when it can be acquired without waiting.
// Rendering is change-driven against the driver's tracked colours, so whatever else
// clears the strip (animations, move prompts) is repaired on the next idle frame.
void ChessLichess::updateClockDisplay() {
  if (!clockAvailable() || gameOver) return;

  if (stopAnimation) { // the clock replaces the corner "thinking" animation
    stopAnimation->store(true);
    stopAnimation = nullptr;
  }

  bool boardMatches = true;
  for (int row = 0; row < 8 && boardMatches; row++)
    for (int col = 0; col < 8; col++)
      if ((board[row][col] != ' ') != boardDriver->getSensorState(row, col)) {
        boardMatches = false;
        break;
      }

  static const char COLORS[2] = {'w', 'b'};
  LedRGB desired[2][CLOCK_SEGMENTS];
  bool changed = false;
  for (int side = 0; side < 2; side++) {
    char color = COLORS[side];
    int row = (color == 'w') ? 7 : 0; // row 0 = rank 8
    float lastFraction = 0.0f;
    int lit = boardMatches ? clockSegments(color, lastFraction) : 0;
    for (int i = 0; i < CLOCK_SEGMENTS; i++) {
      int col = (color == 'w') ? i : 7 - i; // fill from each player's left
      if (i < lit - 1)
        desired[side][i] = LedColors::Yellow;
      else if (i == lit - 1)
        desired[side][i] = clockSegmentColor(lastFraction);
      else
        desired[side][i] = LedColors::Off;
      if (boardDriver->getSquareLED(row, col) != desired[side][i]) changed = true;
    }
  }
  if (!changed) return;
  if (!boardDriver->tryAcquireLEDs()) return; // an animation owns the strip; retry next frame

  for (int side = 0; side < 2; side++) {
    char color = COLORS[side];
    int row = (color == 'w') ? 7 : 0;
    for (int i = 0; i < CLOCK_SEGMENTS; i++)
      boardDriver->setSquareLED(row, (color == 'w') ? i : 7 - i, desired[side][i]);
  }
  boardDriver->showLEDs();
  boardDriver->releaseLEDs();
}
