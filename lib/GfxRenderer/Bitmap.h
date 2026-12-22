#pragma once

#include <HalStorage.h>

#include <cstdint>
#include <memory>

#include "BitmapHelpers.h"

#pragma pack(push, 1)
struct BmpHeader {
  struct {
    uint16_t bfType;
    uint32_t bfSize;
    uint16_t bfReserved1;
    uint16_t bfReserved2;
    uint32_t bfOffBits;
  } fileHeader;
  struct {
    uint32_t biSize;
    int32_t biWidth;
    int32_t biHeight;
    uint16_t biPlanes;
    uint16_t biBitCount;
    uint32_t biCompression;
    uint32_t biSizeImage;
    int32_t biXPelsPerMeter;
    int32_t biYPelsPerMeter;
    uint32_t biClrUsed;
    uint32_t biClrImportant;
  } infoHeader;
  struct RgbQuad {
    uint8_t rgbBlue;
    uint8_t rgbGreen;
    uint8_t rgbRed;
    uint8_t rgbReserved;
  };
  RgbQuad colors[2];
};
#pragma pack(pop)

enum class BmpReaderError : uint8_t {
  Ok = 0,
  FileInvalid,
  SeekStartFailed,

  NotBMP,
  DIBTooSmall,

  BadPlanes,
  UnsupportedBpp,
  UnsupportedCompression,

  BadDimensions,
  ImageTooLarge,
  PaletteTooLarge,

  SeekPixelDataFailed,
  BufferTooSmall,
  OomRowBuffer,
  ShortReadRow,
};

class Bitmap {
 public:
  static const char* errorToString(BmpReaderError err);

  explicit Bitmap(HalFile& file, bool dithering = false, bool imageLevels = false)
      : file(file), dithering(dithering), imageLevels(imageLevels) {}
  ~Bitmap();
  BmpReaderError parseHeaders();
  BmpReaderError readNextRow(uint8_t* data, uint8_t* rowBuffer) const;
  BmpReaderError rewindToData() const;
  // Unprocessed luminance of display-order row y (0 = top), without changing dither state.
  BmpReaderError readRowGray(int y, uint8_t* gray, uint8_t* rowBuffer) const;
  bool hasNativePalette() const { return nativePalette; }
  // Downsample high-color images before error diffusion. This is intentionally
  // limited to smaller output dimensions; the renderer still handles upscale.
  bool setDitheredOutputSize(int targetWidth, int targetHeight);
  // Image viewer BW looks, set before parseHeaders(): every pixel comes out black (0) or
  // white (3), black when its adjusted luminance is below blackBelow. With dithering on,
  // 1-bit Atkinson diffusion replaces the threshold. 0 keeps the 4-level output.
  void setBwOutput(const uint8_t blackBelow) { bwBlackBelow = blackBelow; }
  // Serve rows from a copy of the file's pixel data (pixelDataBytes() from bfOffBits) instead
  // of the file. The caller keeps it alive while the Bitmap reads.
  size_t pixelDataBytes() const { return static_cast<size_t>(rowBytes) * height; }
  void setPixelData(const uint8_t* data) { pixelData = data; }
  int getWidth() const { return outputWidth; }
  int getHeight() const { return outputHeight; }
  bool isTopDown() const { return topDown; }
  bool hasGreyscale() const { return bpp > 1; }
  int getRowBytes() const { return rowBytes; }
  bool is1Bit() const { return bpp == 1; }
  uint16_t getBpp() const { return bpp; }

 private:
  static uint16_t readLE16(HalFile& f);
  static uint32_t readLE32(HalFile& f);
  uint8_t pixelLuminance(const uint8_t* row, int x) const;
  BmpReaderError readAveragedRow(uint8_t* rowBuffer) const;

  HalFile& file;
  bool dithering = false;
  bool imageLevels = false;
  uint8_t bwBlackBelow = 0;
  const uint8_t* pixelData = nullptr;
  int width = 0;
  int height = 0;
  bool topDown = false;
  uint32_t bfOffBits = 0;
  uint16_t bpp = 0;
  uint32_t colorsUsed = 0;
  bool nativePalette = false;  // true if all palette entries map to native gray levels
  int rowBytes = 0;
  int outputWidth = 0;
  int outputHeight = 0;
  // Set by setDitheredOutputSize(): outputWidth area sums, then outputWidth
  // horizontal sums of source row rowSumsY.
  std::unique_ptr<uint32_t[]> resampleSums;
  uint8_t paletteLum[256] = {};

  // Dithering state (mutable for const methods)
  mutable int16_t* errorCurRow = nullptr;
  mutable int16_t* errorNextRow = nullptr;
  mutable int sourceRowsRead = 0;
  mutable int outputRowsRead = 0;
  mutable int rowSumsY = -1;

  mutable AtkinsonDitherer* atkinsonDitherer = nullptr;
  mutable FloydSteinbergDitherer* fsDitherer = nullptr;
  mutable std::unique_ptr<Atkinson1BitDitherer> bwDitherer;
};
