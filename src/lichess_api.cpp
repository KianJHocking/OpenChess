#include "lichess_api.h"
#include "web_logger.h"
#include <ArduinoJson.h>
#include <HTTPClient.h>
#include <WiFi.h>
#include <WiFiClientSecure.h>

static const uint16_t LICHESS_HTTP_TIMEOUT_MS = 10000;

// Static member initialization
String LichessAPI::apiToken = "";

void LichessAPI::setToken(const String& token) {
  apiToken = token;
}

String LichessAPI::getToken() {
  return apiToken;
}

bool LichessAPI::hasToken() {
  return apiToken.length() > 0;
}

// Uses the Arduino-ESP32 HTTPClient (same approach as ota_updater.cpp) because Lichess
// answers HTTP/1.1 requests with "Transfer-Encoding: chunked" bodies. The previous
// hand-rolled reader glued the hex chunk-size lines into the body and also stopped
// reading as soon as available() momentarily hit 0, producing unparseable JSON.
int LichessAPI::makeHttpRequest(const String& method, const String& path, String& responseBody, const String& requestBody) {
  responseBody = "";

  WiFiClientSecure client;
  client.setInsecure(); // For simplicity; in production, use proper cert validation

  HTTPClient http;
  http.setTimeout(LICHESS_HTTP_TIMEOUT_MS);
  http.setReuse(false);
  if (!http.begin(client, LICHESS_API_HOST, LICHESS_API_PORT, path, true)) {
    webLog.println("Lichess API: Failed to start request " + path);
    return HTTPC_ERROR_CONNECTION_REFUSED;
  }

  http.addHeader("Authorization", "Bearer " + apiToken);
  http.addHeader("Accept", "application/json");

  int status;
  if (method == "POST") {
    http.addHeader("Content-Type", "application/x-www-form-urlencoded");
    // HTTPClient only emits Content-Length for non-empty payloads; RFC 9110 wants it on every POST
    if (requestBody.length() == 0) http.addHeader("Content-Length", "0");
    status = http.POST(requestBody);
  } else {
    status = http.GET();
  }

  if (status > 0) {
    responseBody = http.getString();
  } else {
    webLog.printf("Lichess API: %s %s failed: %s\n", method.c_str(), path.c_str(), HTTPClient::errorToString(status).c_str());
  }

  http.end();
  return status;
}

bool LichessAPI::verifyToken(String& username) {
  String response;
  int status = makeHttpRequest("GET", "/api/account", response);
  if (status != HTTP_CODE_OK) {
    // Lichess returns a short JSON body such as {"error":"No such token"} on 401
    if (status > 0) webLog.printf("Lichess API: /api/account returned HTTP %d: %s\n", status, response.c_str());
    return false;
  }

  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, response);
  if (error) {
    webLog.printf("Lichess API: JSON parse error in verifyToken: %s\n", error.c_str());
    return false;
  }

  if (!doc.containsKey("username")) {
    webLog.println("Lichess API: /api/account response has no username field");
    return false;
  }

  username = doc["username"].as<String>();
  webLog.println("Lichess API: Verified token for user: " + username);
  return true;
}

bool LichessAPI::pollForGameEvent(LichessEvent& event, const String& ignoreGameId) {
  // Use the /api/account/playing endpoint to get current games
  String response;
  int status = makeHttpRequest("GET", "/api/account/playing", response);
  if (status != HTTP_CODE_OK) {
    if (status > 0) webLog.printf("Lichess API: /api/account/playing returned HTTP %d: %s\n", status, response.c_str());
    return false;
  }

  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, response);
  if (error) {
    webLog.printf("Lichess API: JSON parse error in pollForGameEvent: %s\n", error.c_str());
    return false;
  }

  // Pick the first active game that was not explicitly ignored
  for (JsonObject game : doc["nowPlaying"].as<JsonArray>()) {
    String gameId = game["gameId"].as<String>();
    if (gameId.length() == 0 || gameId == ignoreGameId) continue;

    event.type = LichessEventType::GAME_START;
    event.gameId = gameId;
    event.fen = game["fen"].as<String>();
    event.speed = game["speed"].as<String>();

    String color = game["color"].as<String>();
    event.myColor = (color == "white") ? 'w' : 'b';

    webLog.println("Lichess: Found active game: " + event.gameId + " (" + event.speed + ")");
    return true;
  }

  return false;
}

bool LichessAPI::pollGameStream(const String& gameId, LichessGameState& state, String* rejectReason) {
  WiFiClientSecure client;
  client.setInsecure();

  if (!client.connect(LICHESS_API_HOST, LICHESS_API_PORT)) {
    return false;
  }

  String request = "GET /api/board/game/stream/" + gameId + " HTTP/1.1\r\n";
  request += "Host: " LICHESS_API_HOST "\r\n";
  request += "Authorization: Bearer " + apiToken + "\r\n";
  request += "Accept: application/x-ndjson\r\n";
  request += "Connection: close\r\n\r\n";

  client.print(request);

  unsigned long timeout = millis() + 15000;
  bool headersDone = false;
  String jsonLine = "";
  bool foundData = false;
  bool isChunked = false;
  int httpStatus = 0;

  while (client.connected() || client.available()) {
    if (millis() > timeout) {
      break;
    }

    if (client.available()) {
      String line = client.readStringUntil('\n');

      if (!headersDone) {
        // Status line, e.g. "HTTP/1.1 400 Bad Request"
        if (httpStatus == 0 && line.startsWith("HTTP/")) {
          httpStatus = line.substring(9, 12).toInt();
        }
        // Check for chunked transfer encoding in headers
        String lowerLine = line;
        lowerLine.toLowerCase();
        if (lowerLine.indexOf("transfer-encoding: chunked") >= 0) {
          isChunked = true;
        }
      }

      line.trim();

      if (!headersDone) {
        if (line.length() == 0) {
          headersDone = true;
        }
        continue;
      }

      // Skip empty lines (keep-alive)
      if (line.length() == 0) {
        continue;
      }

      // If chunked encoding, skip chunk size lines (hex numbers)
      if (isChunked) {
        // Check if this is a chunk size (hex number)
        bool isChunkSize = true;
        for (size_t i = 0; i < line.length(); i++) {
          char c = line[i];
          if (!((c >= '0' && c <= '9') || (c >= 'a' && c <= 'f') || (c >= 'A' && c <= 'F'))) {
            isChunkSize = false;
            break;
          }
        }
        if (isChunkSize && line.length() <= 8) {
          continue; // Skip chunk size line
        }
      }

      // Must start with '{' to be valid JSON
      if (line[0] != '{') {
        continue;
      }

      jsonLine = line;
      foundData = true;
      break; // Got one event, process it
    }

    delay(10);
  }

  client.stop();

  // Lichess answers refusals (wrong time control, bad token, unknown game) with a 4xx
  // and a one-line JSON body such as {"error":"This game cannot be played with the Board API."}
  if (httpStatus != 0 && httpStatus != 200) {
    webLog.printf("Lichess: Game stream HTTP %d: %s\n", httpStatus, jsonLine.c_str());
    if (rejectReason && httpStatus >= 400 && httpStatus < 500)
      *rejectReason = jsonLine.length() > 0 ? jsonLine : "HTTP " + String(httpStatus);
    return false;
  }

  if (!foundData || jsonLine.length() == 0) {
    webLog.println("Lichess: No JSON data received from game stream");
    return false;
  }

  webLog.println("Lichess: Game stream JSON: " + jsonLine.substring(0, min((size_t)200, jsonLine.length())));

  // Try to parse as gameFull first, then as gameState
  if (parseGameFullEvent(jsonLine, state)) {
    return true;
  }

  webLog.println("Lichess: parseGameFullEvent failed, trying parseGameStateEvent");
  return parseGameStateEvent(jsonLine, state);
}

// Parse a space-separated UCI moves string into a move count and the last move.
static void parseMovesList(const String& moves, int& moveCount, String& lastMove) {
  moveCount = 0;
  if (moves.length() > 0) {
    moveCount = 1;
    for (size_t i = 0; i < moves.length(); i++)
      if (moves[i] == ' ') moveCount++;
    int lastSpace = moves.lastIndexOf(' ');
    lastMove = (lastSpace >= 0) ? moves.substring(lastSpace + 1) : moves;
  } else {
    lastMove = "";
  }
}

// Check whether the game has ended and populate state accordingly.
static void checkGameEndStatus(JsonObject obj, LichessGameState& state) {
  String status = obj["status"].as<String>();
  state.status = status;
  if (status == "mate" || status == "resign" || status == "stalemate" || status == "timeout" || status == "draw" || status == "outoftime" || status == "aborted") {
    state.gameEnded = true;
    if (obj.containsKey("winner"))
      state.winner = obj["winner"].as<String>();
  }
}

// Copy wtime/btime (ms) from a gameFull.state or gameState object, if present.
static void parseClockTimes(JsonObject obj, LichessGameState& state) {
  if (obj["wtime"].is<long long>() && obj["btime"].is<long long>()) {
    state.whiteTimeMs = obj["wtime"].as<long long>();
    state.blackTimeMs = obj["btime"].as<long long>();
  }
}

// ---------------------------------------------------------------

bool LichessAPI::parseGameFullEvent(const String& json, LichessGameState& state) {
  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, json);
  if (error) {
    webLog.println("Lichess: JSON parse error in parseGameFullEvent");
    return false;
  }

  // Check if this is a "gameFull" event
  if (!doc.containsKey("type") || doc["type"].as<String>() != "gameFull") {
    // Try to parse anyway if it has the right structure
    if (!doc.containsKey("id") && !doc.containsKey("state")) {
      return false;
    }
  }

  state.gameId = doc["id"].as<String>();
  state.gameStarted = true;
  state.gameEnded = false;

  // Get player color
  String whiteId = doc["white"]["id"].as<String>();
  String myId = "";

  // We need to know our username to determine color
  // For now, use the "white"/"black" approach from the initial event
  if (doc.containsKey("white") && doc.containsKey("black")) {
    // Check which one has aiLevel (if any) - that's the bot
    if (doc["white"].containsKey("aiLevel")) {
      state.myColor = 'b'; // We're Black, White is AI
    } else if (doc["black"].containsKey("aiLevel")) {
      state.myColor = 'w'; // We're White, Black is AI
    }
  }

  // Get game state
  if (doc.containsKey("state")) {
    JsonObject stateObj = doc["state"];
    String moves = stateObj["moves"].as<String>();

    int moveCount = 0;
    parseMovesList(moves, moveCount, state.lastMove);
    state.plyCount = moveCount;
    state.isMyTurn = ((moveCount % 2 == 0) && state.myColor == 'w') || ((moveCount % 2 == 1) && state.myColor == 'b');

    // Get FEN if available
    if (stateObj.containsKey("fen")) {
      state.fen = stateObj["fen"].as<String>();
    }

    parseClockTimes(stateObj, state);
    checkGameEndStatus(stateObj, state);
  }

  // Clock configuration is absent for unlimited and correspondence games
  if (doc["clock"]["initial"].is<long long>()) {
    state.clockInitialMs = doc["clock"]["initial"].as<long long>();
  }

  // Get initial FEN if provided
  if (doc.containsKey("initialFen") && doc["initialFen"].as<String>() != "startpos") {
    state.fen = doc["initialFen"].as<String>();
  }

  return true;
}

bool LichessAPI::parseGameStateEvent(const String& json, LichessGameState& state) {
  JsonDocument doc;
  DeserializationError error = deserializeJson(doc, json);
  if (error) {
    return false;
  }

  // Check if this is a "gameState" event
  String type = doc["type"].as<String>();
  if (type != "gameState") {
    // Could be chatLine or other events
    return false;
  }

  String moves = doc["moves"].as<String>();

  int moveCount = 0;
  parseMovesList(moves, moveCount, state.lastMove);
  state.plyCount = moveCount;
  state.isMyTurn = ((moveCount % 2 == 0) && state.myColor == 'w') || ((moveCount % 2 == 1) && state.myColor == 'b');

  parseClockTimes(doc.as<JsonObject>(), state);
  checkGameEndStatus(doc.as<JsonObject>(), state);

  return true;
}

bool LichessAPI::makeMove(const String& gameId, const String& move) {
  String path = "/api/board/game/" + gameId + "/move/" + move;
  String response;
  int status = makeHttpRequest("POST", path, response);

  // Lichess answers 200 {"ok":true} on success, 400 {"error":"..."} otherwise
  if (status == HTTP_CODE_OK) {
    webLog.println("Lichess: Move sent successfully: " + move);
    return true;
  }

  webLog.printf("Lichess: Move %s failed (HTTP %d): %s\n", move.c_str(), status, response.c_str());
  return false;
}

bool LichessAPI::resignGame(const String& gameId) {
  String path = "/api/board/game/" + gameId + "/resign";
  String response;
  int status = makeHttpRequest("POST", path, response);
  if (status != HTTP_CODE_OK) webLog.printf("Lichess: Resign failed (HTTP %d): %s\n", status, response.c_str());
  return status == HTTP_CODE_OK;
}
