// Image coverage check for the render tests; mirrors tests/check_image.cpp
// from the former C++ implementation (std::ifstream/std::vector/std::string
// replaced with stdio + malloc + fixed-size token buffers).

#include <ctype.h>
#include <stdbool.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>

// Upper bound for a header token; PPM header tokens are short numbers.
#define TOKEN_MAX 64

static bool skip_whitespace_and_comments(const uint8_t* data, size_t size, size_t* pos)
{
    while (*pos < size) {
        const char c = (char)data[*pos];
        if (c == '#') {
            while (*pos < size && data[*pos] != '\n') {
                ++(*pos);
            }
            continue;
        }
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r') {
            ++(*pos);
            continue;
        }
        return true;
    }
    return false;
}

// Reads the next token into `token` (NUL-terminated). Returns false at end
// of data or when a token does not fit in the buffer.
static bool read_token(const uint8_t* data, size_t size, size_t* pos, char* token, size_t tokenSize)
{
    if (!skip_whitespace_and_comments(data, size, pos)) {
        return false;
    }
    size_t length = 0;
    while (*pos < size) {
        const char c = (char)data[*pos];
        if (c == ' ' || c == '\t' || c == '\n' || c == '\r' || c == '#') {
            break;
        }
        if (length + 1 >= tokenSize) {
            return false;
        }
        token[length++] = c;
        ++(*pos);
    }
    token[length] = '\0';
    return length != 0;
}

static int int_abs(int value)
{
    return value < 0 ? -value : value;
}

// Reads the whole file into a malloc'd buffer; returns NULL on error.
static uint8_t* read_file(const char* path, size_t* outSize)
{
    FILE* file = fopen(path, "rb");
    if (file == NULL) {
        return NULL;
    }
    if (fseek(file, 0, SEEK_END) != 0) {
        fclose(file);
        return NULL;
    }
    const long fileSize = ftell(file);
    if (fileSize < 0) {
        fclose(file);
        return NULL;
    }
    rewind(file);
    uint8_t* data = malloc((size_t)fileSize);
    if (data == NULL) {
        fclose(file);
        return NULL;
    }
    const size_t readCount = fread(data, 1, (size_t)fileSize, file);
    fclose(file);
    *outSize = readCount;
    return data;
}

int main(int argc, char** argv)
{
    if (argc < 3) {
        fprintf(stderr, "usage: %s <image.ppm> <minNonBackgroundFraction>\n", argv[0]);
        return 2;
    }
    const char* path = argv[1];
    const double minCoverage = strtod(argv[2], NULL);

    size_t dataSize = 0;
    uint8_t* data = read_file(path, &dataSize);
    if (data == NULL) {
        fprintf(stderr, "check_image: failed to open %s\n", path);
        return 2;
    }
    if (dataSize == 0) {
        fprintf(stderr, "check_image: %s is empty\n", path);
        free(data);
        return 1;
    }

    size_t pos = 0;
    char magic[TOKEN_MAX];
    char widthToken[TOKEN_MAX];
    char heightToken[TOKEN_MAX];
    char maxToken[TOKEN_MAX];
    if (!read_token(data, dataSize, &pos, magic, sizeof(magic)) || strcmp(magic, "P6") != 0 ||
        !read_token(data, dataSize, &pos, widthToken, sizeof(widthToken)) ||
        !read_token(data, dataSize, &pos, heightToken, sizeof(heightToken)) ||
        !read_token(data, dataSize, &pos, maxToken, sizeof(maxToken))) {
        fprintf(stderr, "check_image: invalid PPM header\n");
        free(data);
        return 1;
    }
    const long width = strtol(widthToken, NULL, 10);
    const long height = strtol(heightToken, NULL, 10);
    const long maxValue = strtol(maxToken, NULL, 10);
    if (width <= 0 || height <= 0 || maxValue != 255) {
        fprintf(stderr, "check_image: unsupported PPM dimensions or max value\n");
        free(data);
        return 1;
    }
    if (pos < dataSize && data[pos] == '\r') {
        ++pos;
    }
    if (pos < dataSize && (data[pos] == ' ' || data[pos] == '\n' || data[pos] == '\t')) {
        ++pos;
    }

    const size_t pixelCount = (size_t)width * (size_t)height;
    if (pixelCount == 0 || dataSize - pos < pixelCount * 3) {
        fprintf(stderr, "check_image: truncated pixel data\n");
        free(data);
        return 1;
    }

    const uint8_t* pixels = data + pos;
    // The top-left pixel is the clear/background color in the raster and ray
    // traced examples, and the first pattern sample in the compute example.
    const uint8_t bg[3] = {pixels[0], pixels[1], pixels[2]};
    size_t differing = 0;
    for (size_t i = 0; i < pixelCount; ++i) {
        const int dr = (int)pixels[i * 3 + 0] - (int)bg[0];
        const int dg = (int)pixels[i * 3 + 1] - (int)bg[1];
        const int db = (int)pixels[i * 3 + 2] - (int)bg[2];
        if (int_abs(dr) + int_abs(dg) + int_abs(db) > 24) {
            ++differing;
        }
    }
    const double coverage = (double)differing / (double)pixelCount;
    printf("image=%ldx%ld coverage=%.4f min=%.4f\n", width, height, coverage, minCoverage);
    if (coverage < minCoverage) {
        fprintf(stderr, "check_image: coverage %.4f below required %.4f\n", coverage, minCoverage);
        free(data);
        return 1;
    }
    free(data);
    return 0;
}