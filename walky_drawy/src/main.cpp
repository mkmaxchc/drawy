#include <Arduino.h>
#include <SPI.h>
#include <SD.h>
#include <TFT_eSPI.h>
#include <XPT2046_Touchscreen.h>

// PIN CYD
#define XPT2046_IRQ 36
#define XPT2046_MOSI 32
#define XPT2046_MISO 39
#define XPT2046_CLK 25
#define XPT2046_CS 33
#define TFT_BL 21

#define SD_CS 5
#define SD_MOSI 23
#define SD_MISO 19
#define SD_SCK 18

const int screenWidth = 320;
const int screenHeight = 240;
const int paletteHeight = 20;
const int topUiHeight = 40;
const int canvasBottom = screenHeight - paletteHeight;
const int canvasWidth = screenWidth;
const int canvasHeight = canvasBottom - topUiHeight;
const int numColors = 13;
const int maxPenSize = 20;
const uint8_t whiteIndex = 12;

SPIClass touchSPI = SPIClass(HSPI);
XPT2046_Touchscreen touch(XPT2046_CS, XPT2046_IRQ);
TFT_eSPI tft = TFT_eSPI();

uint8_t currentColorIndex = 0;
int penSize = 2;
int last_x = -1;
int last_y = -1;
bool sdReady = false;
bool saveTouchLatch = false;

// File browser variables
bool isFileBrowserMode = false;
int currentFileIndex = 0;
int totalFiles = 0;

void drawPalette();
bool deleteCurrentViewedFile();
void drawSaveButton(bool active);
int getLatestFileIndex();   

uint16_t palette[numColors] = {
    TFT_BLACK, TFT_RED, TFT_GREEN, TFT_BLUE,
    TFT_YELLOW, TFT_ORANGE, 0xfd3b, TFT_CYAN,
    TFT_MAROON, TFT_PURPLE, TFT_NAVY, TFT_DARKGREY, TFT_WHITE
};

// Buffer canvas a 8 bit: 320 x 180 x 1 byte = 57600 byte
static uint8_t canvasBuffer[canvasWidth * canvasHeight];

int canvasIndex(int x, int yScreen) {
    return (yScreen - topUiHeight) * canvasWidth + x;
}

bool isInsideCanvas(int x, int yScreen) {
    return x >= 0 && x < canvasWidth && yScreen >= topUiHeight && yScreen < canvasBottom;
}

uint16_t currentColor() {
    return palette[currentColorIndex];
}

void updateColorCircle() {
    tft.fillCircle(94, 20, 11, TFT_WHITE);
    tft.fillCircle(94, 20, 8, currentColor());
    tft.drawCircle(94, 20, 8, TFT_BLACK);
}

void drawStatus(const char* msg, uint16_t color) {
    // Etichetta stato SD (non pulsante), sotto la top bar
    const int sx = 6;
    const int sy = topUiHeight + 2;
    const int sw = 70;
    const int sh = 16;

    tft.fillRect(sx, sy, sw, sh, TFT_WHITE);
    tft.drawRect(sx, sy, sw, sh, TFT_LIGHTGREY);

    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(color, TFT_WHITE);
    tft.drawString(msg, sx + (sw / 2), sy + (sh / 2), 2);

    tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_BLACK, TFT_WHITE);
}

void deselectSpiDevicesForSD() {
    pinMode(XPT2046_CS, OUTPUT);
    digitalWrite(XPT2046_CS, HIGH);

#ifdef TFT_CS
    pinMode(TFT_CS, OUTPUT);
    digitalWrite(TFT_CS, HIGH);
#endif
}

void clearCanvasBuffer(uint8_t colorIndex) {
    for (int i = 0; i < canvasWidth * canvasHeight; i++) {
        canvasBuffer[i] = colorIndex;
    }
}

void drawCanvasPixel(int x, int yScreen, uint8_t colorIndex) {
    if (!isInsideCanvas(x, yScreen)) {
        return;
    }

    canvasBuffer[canvasIndex(x, yScreen)] = colorIndex;
    tft.drawPixel(x, yScreen, palette[colorIndex]);
}

void drawThickPoint(int x, int yScreen, int radius, uint8_t colorIndex) {
    for (int dy = -radius; dy <= radius; dy++) {
        for (int dx = -radius; dx <= radius; dx++) {
            if ((dx * dx) + (dy * dy) <= (radius * radius)) {
                drawCanvasPixel(x + dx, yScreen + dy, colorIndex);
            }
        }
    }
}

void drawBufferedStroke(int x0, int y0, int x1, int y1, uint8_t colorIndex, int size) {
    int radius = max(0, size - 1);

    int dx = abs(x1 - x0);
    int sx = x0 < x1 ? 1 : -1;
    int dy = -abs(y1 - y0);
    int sy = y0 < y1 ? 1 : -1;
    int err = dx + dy;

    while (true) {
        drawThickPoint(x0, y0, radius, colorIndex);

        if (x0 == x1 && y0 == y1) {
            break;
        }

        int e2 = err * 2;
        if (e2 >= dy) {
            err += dy;
            x0 += sx;
        }
        if (e2 <= dx) {
            err += dx;
            y0 += sy;
        }
    }
}

bool initSDCard() {
    deselectSpiDevicesForSD();
    SPI.begin(SD_SCK, SD_MISO, SD_MOSI, SD_CS);

    sdReady = SD.begin(SD_CS, SPI, 500000);
    if (!sdReady) {
        return false;
    }

    uint8_t cardType = SD.cardType();
    if (cardType == CARD_NONE) {
        sdReady = false;
        return false;
    }

    return true;
}

int getMaxDrawIndexOnSD() {
    if (!sdReady) return 0;

    int maxIndex = 0;
    File root = SD.open("/");
    if (!root) return 0;

    File file = root.openNextFile();
    while (file) {
        if (!file.isDirectory()) {
            String name = String(file.name());
            name.toUpperCase();

            // Accetta nomi tipo DRAW123.BMP
            if (name.startsWith("/DRAW") && name.endsWith(".BMP")) {
                int dotPos = name.lastIndexOf('.');
                String numPart = name.substring(5, dotPos); // dopo "/DRAW"
                int idx = numPart.toInt();
                if (idx > maxIndex) {
                    maxIndex = idx;
                }
            } else if (name.startsWith("DRAW") && name.endsWith(".BMP")) {
                int dotPos = name.lastIndexOf('.');
                String numPart = name.substring(4, dotPos); // dopo "DRAW"
                int idx = numPart.toInt();
                if (idx > maxIndex) {
                    maxIndex = idx;
                }
            }
        }

        file.close();
        file = root.openNextFile();
    }

    root.close();
    return maxIndex;
}

bool saveCanvasToSD() {
    if (!sdReady && !initSDCard()) {
        Serial.println("MicroSD non disponibile");
        return false;
    }

    if (SD.cardType() == CARD_NONE) {
        sdReady = false;
        if (!initSDCard()) {
            Serial.println("MicroSD disconnessa");
            return false;
        }
    }

    deselectSpiDevicesForSD();

    char filename[20];
    int fileIndex = getMaxDrawIndexOnSD() + 1;

    if (fileIndex > 999) {
        Serial.println("Limite file raggiunto (DRAW999.BMP)");
        return false;
    }

    snprintf(filename, sizeof(filename), "/DRAW%03d.BMP", fileIndex);

    while (SD.exists(filename) && fileIndex < 999) {
        fileIndex++;
        snprintf(filename, sizeof(filename), "/DRAW%03d.BMP", fileIndex);
    }

    if (SD.exists(filename)) {
        Serial.println("Nessun nome file disponibile");
        return false;
    }

    File file = SD.open(filename, FILE_WRITE);
    if (!file) {
        Serial.println("Impossibile creare file BMP");
        sdReady = false;
        return false;
    }

    const uint32_t imageSize = canvasWidth * canvasHeight * 3;
    const uint32_t fileSize = 54 + imageSize;
    uint8_t header[54] = {0};

    header[0] = 'B';
    header[1] = 'M';
    header[2] = fileSize & 0xFF;
    header[3] = (fileSize >> 8) & 0xFF;
    header[4] = (fileSize >> 16) & 0xFF;
    header[5] = (fileSize >> 24) & 0xFF;
    header[10] = 54;
    header[14] = 40;
    header[18] = canvasWidth & 0xFF;
    header[19] = (canvasWidth >> 8) & 0xFF;
    header[22] = canvasHeight & 0xFF;
    header[23] = (canvasHeight >> 8) & 0xFF;
    header[26] = 1;
    header[28] = 24;
    header[34] = imageSize & 0xFF;
    header[35] = (imageSize >> 8) & 0xFF;
    header[36] = (imageSize >> 16) & 0xFF;
    header[37] = (imageSize >> 24) & 0xFF;

    if (file.write(header, sizeof(header)) != sizeof(header)) {
        file.close();
        Serial.println("Errore scrittura header BMP");
        sdReady = false;
        return false;
    }

    uint8_t rowBuffer[canvasWidth * 3];

    for (int y = canvasHeight - 1; y >= 0; y--) {
        int rowPos = 0;
        int rowStart = y * canvasWidth;

        for (int x = 0; x < canvasWidth; x++) {
            uint8_t colorIndex = canvasBuffer[rowStart + x];
            uint16_t c = palette[colorIndex];

            uint8_t r = ((c >> 11) & 0x1F) * 255 / 31;
            uint8_t g = ((c >> 5) & 0x3F) * 255 / 63;
            uint8_t b = (c & 0x1F) * 255 / 31;

            rowBuffer[rowPos++] = b;
            rowBuffer[rowPos++] = g;
            rowBuffer[rowPos++] = r;
        }

        if (file.write(rowBuffer, sizeof(rowBuffer)) != sizeof(rowBuffer)) {
            file.close();
            Serial.println("Errore scrittura dati BMP");
            sdReady = false;
            return false;
        }

        yield();
    }

    file.close();
    Serial.print("Immagine salvata: ");
    Serial.println(filename);
    return true;
}

int countBmpFilesOnSD() {
    if (!sdReady) return 0;
    
    int count = 0;
    File root = SD.open("/");
    File file = root.openNextFile();
    
    while (file) {
        if (!file.isDirectory()) {
            String name = String(file.name());
            if (name.endsWith(".BMP") || name.endsWith(".bmp")) {
                count++;
            }
        }
        file.close();
        file = root.openNextFile();
    }
    root.close();
    return count;
}

String getFileNameAtIndex(int index) {
    if (!sdReady) return "NO SD";
    
    int count = 0;
    File root = SD.open("/");
    File file = root.openNextFile();
    
    while (file) {
        if (!file.isDirectory()) {
            String name = String(file.name());
            if (name.endsWith(".BMP") || name.endsWith(".bmp")) {
                if (count == index) {
                    String result = name;
                    file.close();
                    root.close();
                    return result;
                }
                count++;
            }
        }
        file.close();
        file = root.openNextFile();
    }
    root.close();
    return "NO FILES";
}

void displayBmpThumbnail(const char* filename) {
    File file = SD.open(filename, FILE_READ);
    if (!file) {
        Serial.println("Impossibile aprire file BMP");
        return;
    }

    file.seek(54);

    uint8_t rowBuffer[canvasWidth * 3];

    for (int row = 0; row < canvasHeight; row++) {
        if (file.read(rowBuffer, canvasWidth * 3) != canvasWidth * 3) {
            break;
        }

        int screenY = topUiHeight + (canvasHeight - 1 - row);

        for (int x = 0; x < canvasWidth; x++) {
            uint8_t b = rowBuffer[x * 3];
            uint8_t g = rowBuffer[x * 3 + 1];
            uint8_t r = rowBuffer[x * 3 + 2];

            uint16_t color = ((r & 0xF8) << 8) | ((g & 0xFC) << 3) | ((b & 0xF8) >> 3);
            tft.drawPixel(x, screenY, color);
        }

        yield();
    }

    file.close();
}

void drawFileBrowserUI() {
    tft.fillScreen(TFT_WHITE);

    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_BLACK, TFT_WHITE);
    tft.drawString("FILE BROWSER", screenWidth / 2, 20, 4);

    if (totalFiles > 0) {
        String fileName = getFileNameAtIndex(currentFileIndex);
        String fullPath = fileName;
        if (!fullPath.startsWith("/")) {
            fullPath = "/" + fullPath;
        }

        displayBmpThumbnail(fullPath.c_str());

        tft.setTextColor(TFT_NAVY, TFT_WHITE);
        tft.drawString(fileName, screenWidth / 2, 8, 2);

        char counter[30];
        snprintf(counter, sizeof(counter), "%d di %d", currentFileIndex + 1, totalFiles);
        tft.setTextColor(TFT_BLACK, TFT_WHITE);
        tft.drawString(counter, 280, 8, 2);
    } else {
        tft.setTextColor(TFT_RED, TFT_WHITE);
        tft.drawString("NO FILES", screenWidth / 2, screenHeight / 2, 4);
    }

    // Pulsanti in basso, coerenti con il loop
    tft.setTextColor(TFT_BLACK, TFT_WHITE);

    tft.drawRoundRect(5, 190, 70, 40, 5, TFT_BLACK);      // INDIETRO
    tft.drawString("<<", 40, 210, 2);

    tft.drawRoundRect(82, 190, 70, 40, 5, TFT_BLACK);     // CANC
    tft.drawString("CANC", 117, 210, 2);

    tft.drawRoundRect(159, 190, 70, 40, 5, TFT_BLACK);    // ESCI
    tft.drawString("ESCI", 194, 210, 2);

    tft.drawRoundRect(236, 190, 79, 40, 5, TFT_BLACK);    // AVANTI
    tft.drawString(">>", 275, 210, 2);

    tft.setTextDatum(TL_DATUM);
}

void drawUI() {
    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(TFT_BLACK, TFT_WHITE);

    // -, +, SIZE, FILES, SAVE, CANC (compatti)
    tft.drawRoundRect(4,   8, 24, 24, 4, TFT_BLACK);   // -
    tft.drawString("-", 16, 20, 2);

    tft.drawRoundRect(32,  8, 24, 24, 4, TFT_BLACK);   // +
    tft.drawString("+", 44, 20, 2);

    tft.drawRoundRect(60,  8, 28, 24, 4, TFT_BLACK);   // size
    tft.drawNumber(penSize, 74, 20, 2);

    tft.drawRoundRect(262,  8, 26, 24, 4, TFT_BLACK);   // FILES
    tft.drawString("F", 276, 20, 2);

    drawSaveButton(false);                               // SAVE (normale)

    //tft.drawRoundRect(290, 8, 26, 24, 4, TFT_BLACK);   // SAVE
    //tft.drawString("S", 304, 20, 2);

    tft.drawRoundRect(110, 8, 26, 24, 4, TFT_BLACK);   // CANC
    tft.drawString("C", 124, 20, 2);

    tft.setTextDatum(TL_DATUM);
}

void clearCanvas() {
    clearCanvasBuffer(whiteIndex);
    tft.fillScreen(TFT_WHITE);           // Pulisce l'intera schermata
    drawUI();                             // Ridisegna la UI
    drawPalette();                        // Ridisegna la palette
    tft.drawFastHLine(0, canvasBottom - 1, screenWidth, TFT_SILVER);
    updateColorCircle();
}

void drawPalette() {
    int boxW = screenWidth / numColors;
    for (int i = 0; i < numColors; i++) {
        tft.fillRect(i * boxW, canvasBottom, boxW, paletteHeight, palette[i]);
        tft.drawRect(i * boxW, canvasBottom, boxW, paletteHeight, TFT_WHITE);
    }
}

void setup() {
    Serial.begin(115200);

    pinMode(TFT_BL, OUTPUT);
    digitalWrite(TFT_BL, HIGH);

    tft.begin();
    tft.setRotation(1);
    tft.invertDisplay(true);
    tft.fillScreen(TFT_WHITE);

    drawPalette();
    clearCanvas();

if (initSDCard()) {
    Serial.println("MicroSD inizializzata");
    drawStatus("SD OK", TFT_DARKGREY);
} else {
    Serial.println("MicroSD non trovata");
    drawStatus("NO SD", TFT_RED);
}

    touchSPI.begin(XPT2046_CLK, XPT2046_MISO, XPT2046_MOSI, XPT2046_CS);
    touch.begin(touchSPI);
    touch.setRotation(1);
}

void loop() {
    if (!touch.touched()) {
        saveTouchLatch = false;
        last_x = -1;
        last_y = -1;
        return;
    }

    TS_Point p = touch.getPoint();

int16_t x = map(p.x, 200, 3700, 0, screenWidth);
int16_t y = map(p.y, 240, 3800, 0, screenHeight);

x = constrain(x, 0, screenWidth - 1);
y = constrain(y, 0, screenHeight - 1);

// FILE BROWSER: pulsanti in basso
if (isFileBrowserMode && y >= (screenHeight - 50)) {
    if (x >= 5 && x <= 75) {
        // INDIETRO
        if (totalFiles > 0 && currentFileIndex > 0) {
            currentFileIndex--;
            drawFileBrowserUI();
        }
        delay(180);
        return;
    }

    if (x >= 82 && x <= 152) {
        // CANC file
        if (deleteCurrentViewedFile()) {
            if (totalFiles > 0) {
                drawFileBrowserUI();
            } else {
                isFileBrowserMode = false;
                clearCanvas();
                drawStatus("NO FILE", TFT_RED);
            }
        } else {
            tft.setTextDatum(MC_DATUM);
            tft.setTextColor(TFT_RED, TFT_WHITE);
            tft.drawString("DEL ERR", screenWidth / 2, 46, 2);
            tft.setTextDatum(TL_DATUM);
        }
        delay(220);
        return;
    }

    if (x >= 159 && x <= 229) {
        // ESCI
        isFileBrowserMode = false;
        clearCanvas();
        delay(180);
        return;
    }

    if (x >= 236 && x <= 319) {
        // AVANTI
        if (totalFiles > 0 && currentFileIndex < (totalFiles - 1)) {
            currentFileIndex++;
            drawFileBrowserUI();
        }
        delay(180);
        return;
    }

    return;
}

if (isFileBrowserMode) {
    last_x = -1;
    last_y = -1;
    return;
}

// DRAWING MODE: palette in basso
if (y >= canvasBottom) {
    int colorIndex = x / (screenWidth / numColors);
    if (colorIndex >= 0 && colorIndex < numColors) {
        currentColorIndex = colorIndex;
        updateColorCircle();
    }
    last_x = -1;
    last_y = -1;
    return;
}

// DRAWING MODE: top bar compatta
if (y < topUiHeight) {
    // - button
    if (x >= 4 && x <= 27) {
        if (penSize > 1) penSize--;
        drawUI();
        delay(120);
    }
    // + button
    else if (x >= 32 && x <= 55) {
        if (penSize < maxPenSize) penSize++;
        drawUI();
        delay(120);
    }
    // FILES
    else if (x >= 262 && x <= 287) {
        if (sdReady) {
            isFileBrowserMode = true;
            totalFiles = countBmpFilesOnSD();
            currentFileIndex = 0;

            if (totalFiles > 0) {
                currentFileIndex = getLatestFileIndex();
                drawFileBrowserUI();
            } else {
                tft.fillScreen(TFT_WHITE);
                tft.setTextDatum(MC_DATUM);
                tft.setTextColor(TFT_RED, TFT_WHITE);
                tft.drawString("NO FILES", screenWidth / 2, screenHeight / 2, 2);
                delay(1200);
                isFileBrowserMode = false;
                clearCanvas();
            }
        } else {
            drawStatus("NO SD", TFT_RED);
        }
        delay(180);
    }
    // SAVE
    else if (x >= 290 && x <= 315) {
        if (!saveTouchLatch) {
            saveTouchLatch = true;

            // Evidenzia SAVE in giallo durante tutto il salvataggio
            drawSaveButton(true);
            yield();

            bool ok = saveCanvasToSD();

            // Ripristina SAVE normale
            drawSaveButton(false);

            if (ok) {
                drawStatus("SAVED", TFT_DARKGREEN);
            } else {
                drawStatus("ERR SD", TFT_RED);
            }

            delay(250);
            drawStatus(sdReady ? "SD OK" : "NO SD", sdReady ? TFT_DARKGREY : TFT_RED);
        }
    }
    // CANC
    else if (x >= 110 && x <= 135) {
        clearCanvas();
        delay(180);
    }

    last_x = -1;
    last_y = -1;
    return;
}

// DRAWING MODE: canvas area
if (isInsideCanvas(x, y)) {
    if (last_x == -1) {
        drawThickPoint(x, y, max(0, penSize - 1), currentColorIndex);
    } else {
        drawBufferedStroke(last_x, last_y, x, y, currentColorIndex, penSize);
    }
    last_x = x;
    last_y = y;
    return;
}

last_x = -1;
last_y = -1;
}

// Aggiungi tra le funzioni utility (per esempio dopo getFileNameAtIndex)
bool deleteCurrentViewedFile() {
    if (!sdReady || totalFiles <= 0) {
        return false;
    }

    String fileName = getFileNameAtIndex(currentFileIndex);
    if (fileName == "NO SD" || fileName == "NO FILES") {
        return false;
    }

    String fullPath = fileName;
    if (!fullPath.startsWith("/")) {
        fullPath = "/" + fullPath;
    }

    if (!SD.exists(fullPath)) {
        return false;
    }

    bool removed = SD.remove(fullPath);
    if (!removed) {
        return false;
    }

    totalFiles = countBmpFilesOnSD();

    if (totalFiles <= 0) {
        currentFileIndex = 0;
    } else if (currentFileIndex >= totalFiles) {
        currentFileIndex = totalFiles - 1;
    }

    return true;
}

void drawSaveButton(bool active) {
    uint16_t bg = active ? TFT_YELLOW : TFT_WHITE;
    uint16_t fg = TFT_BLACK;

    // Bottone SAVE: x=290, y=8, w=26, h=24
    tft.fillRoundRect(290, 8, 26, 24, 4, bg);
    tft.drawRoundRect(290, 8, 26, 24, 4, TFT_BLACK);

    tft.setTextDatum(MC_DATUM);
    tft.setTextColor(fg, bg);
    tft.drawString("S", 304, 20, 2);
    //tft.setTextDatum(TL_DATUM);
    tft.setTextColor(TFT_BLACK, TFT_WHITE);
}

int getLatestFileIndex() {
    if (!sdReady) return 0;

    int maxNum = -1;
    int maxIdx = 0;
    int count = 0;

    File root = SD.open("/");
    File file = root.openNextFile();

    while (file) {
        if (!file.isDirectory()) {
            String name = String(file.name());
            name.toUpperCase();
            if (name.endsWith(".BMP")) {
                int offset = name.startsWith("/DRAW") ? 5 : (name.startsWith("DRAW") ? 4 : -1);
                if (offset > 0) {
                    int dotPos = name.lastIndexOf('.');
                    int num = name.substring(offset, dotPos).toInt();
                    if (num > maxNum) {
                        maxNum = num;
                        maxIdx = count;
                    }
                }
                count++;
            }
        }
        file.close();
        file = root.openNextFile();
    }
    root.close();
    return maxIdx;
}