// Linux implementations of the platform services (MacPlatform.mm and MacMovie.mm on macOS):
// paths, PNG/JPEG via libpng and libjpeg-turbo, sounds from the desktop's sound theme, the user's
// XDG folders. Movie recording is not implemented on Linux yet.

#include <fcntl.h>
#include <glib.h>

#include <cstdio>  // before jpeglib.h, which needs FILE

#include <jpeglib.h>
#include <png.h>
#include <spawn.h>
#include <sys/wait.h>
#include <unistd.h>

#include <csetjmp>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <filesystem>
#include <fstream>
#include <thread>
#include <vector>

#include "platform/Platform.h"

extern char** environ;

namespace sc::platform {

std::string executableDirectory() {
    std::error_code ec;
    const auto exe = std::filesystem::read_symlink("/proc/self/exe", ec);
    if (ec) return ".";
    return exe.parent_path().string();
}

bool writePNG(const std::string& path, uint32_t width, uint32_t height, const uint8_t* bgra, size_t bytesPerRow) {
    // The pixels are BGRA with the alpha byte unused (as MacPlatform's): written as opaque RGB.
    std::vector<uint8_t> rgb(size_t(width) * height * 3);
    for (uint32_t y = 0; y < height; ++y) {
        const uint8_t* src = bgra + y * bytesPerRow;
        uint8_t* dst = rgb.data() + size_t(y) * width * 3;
        for (uint32_t x = 0; x < width; ++x) {
            dst[3 * x + 0] = src[4 * x + 2];
            dst[3 * x + 1] = src[4 * x + 1];
            dst[3 * x + 2] = src[4 * x + 0];
        }
    }
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    image.width = width;
    image.height = height;
    image.format = PNG_FORMAT_RGB;
    const bool ok = png_image_write_to_file(&image, path.c_str(), 0, rgb.data(), int(width * 3), nullptr) != 0;
    png_image_free(&image);
    return ok;
}

namespace {

// Premultiplies 8-bit BGRA in place, in the stored (sRGB-encoded) values, as CoreGraphics does.
void premultiply(std::vector<uint8_t>& bgra) {
    for (size_t i = 0; i + 3 < bgra.size(); i += 4) {
        const unsigned a = bgra[i + 3];
        if (a == 255) continue;
        for (int c = 0; c < 3; ++c) bgra[i + c] = uint8_t((bgra[i + c] * a + 127) / 255);
    }
}

bool loadPNG(const std::string& path, uint32_t& width, uint32_t& height, std::vector<uint8_t>& bgra) {
    png_image image{};
    image.version = PNG_IMAGE_VERSION;
    if (!png_image_begin_read_from_file(&image, path.c_str())) return false;
    image.format = PNG_FORMAT_BGRA;  // 8-bit sRGB, straight alpha
    std::vector<uint8_t> pixels(PNG_IMAGE_SIZE(image));
    if (!png_image_finish_read(&image, nullptr, pixels.data(), 0, nullptr)) {
        png_image_free(&image);
        return false;
    }
    width = image.width;
    height = image.height;
    bgra = std::move(pixels);
    premultiply(bgra);
    return true;
}

struct JpegError {
    jpeg_error_mgr mgr;
    std::jmp_buf jump;
};

bool loadJPEG(const std::string& path, uint32_t& width, uint32_t& height, std::vector<uint8_t>& bgra) {
    FILE* f = std::fopen(path.c_str(), "rb");
    if (!f) return false;
    jpeg_decompress_struct info{};
    JpegError err{};
    info.err = jpeg_std_error(&err.mgr);
    err.mgr.error_exit = [](j_common_ptr c) { std::longjmp(reinterpret_cast<JpegError*>(c->err)->jump, 1); };
    if (setjmp(err.jump)) {
        jpeg_destroy_decompress(&info);
        std::fclose(f);
        return false;
    }
    jpeg_create_decompress(&info);
    jpeg_stdio_src(&info, f);
    jpeg_read_header(&info, TRUE);
    info.out_color_space = JCS_EXT_BGRA;  // libjpeg-turbo: straight to BGRA, alpha 255
    jpeg_start_decompress(&info);
    width = info.output_width;
    height = info.output_height;
    bgra.assign(size_t(width) * height * 4, 0);
    while (info.output_scanline < info.output_height) {
        JSAMPROW row = bgra.data() + size_t(info.output_scanline) * width * 4;
        jpeg_read_scanlines(&info, &row, 1);
    }
    jpeg_finish_decompress(&info);
    jpeg_destroy_decompress(&info);
    std::fclose(f);
    return true;
}

}  // namespace

bool loadImage(const std::string& path, uint32_t& width, uint32_t& height, std::vector<uint8_t>& bgra) {
    unsigned char magic[8] = {};
    {
        std::ifstream in(path, std::ios::binary);
        if (!in.read(reinterpret_cast<char*>(magic), sizeof magic)) return false;
    }
    if (png_sig_cmp(magic, 0, 8) == 0) return loadPNG(path, width, height, bgra);
    if (magic[0] == 0xFF && magic[1] == 0xD8) return loadJPEG(path, width, height, bgra);
    return false;
}

void playSound(Sound sound) {
    // The desktop's sound theme, played by canberra-gtk-play in the background (no sound if it
    // is missing). Its exit is collected on a detached thread.
    const char* id = sound == Sound::Shutter ? "camera-shutter" : sound == Sound::RecordStart ? "device-added" : "device-removed";
    const char* argv[] = {"canberra-gtk-play", "-i", id, nullptr};
    posix_spawn_file_actions_t actions;
    posix_spawn_file_actions_init(&actions);
    posix_spawn_file_actions_addopen(&actions, 1, "/dev/null", O_WRONLY, 0);
    posix_spawn_file_actions_addopen(&actions, 2, "/dev/null", O_WRONLY, 0);
    pid_t pid;
    const int r = posix_spawnp(&pid, argv[0], &actions, nullptr, const_cast<char* const*>(argv), environ);
    posix_spawn_file_actions_destroy(&actions);
    if (r == 0) std::thread([pid] { waitpid(pid, nullptr, 0); }).detach();
}

std::string userFolder(UserFolder folder) {
    const char* base = g_get_user_special_dir(folder == UserFolder::Pictures ? G_USER_DIRECTORY_PICTURES : G_USER_DIRECTORY_VIDEOS);
    std::filesystem::path dir = base ? base : g_get_home_dir();
    dir /= "Stellar Cartography";
    std::error_code ec;
    std::filesystem::create_directories(dir, ec);
    return dir.string();
}

std::string timestampForFileName() {
    const std::time_t now = std::time(nullptr);
    std::tm local{};
    localtime_r(&now, &local);
    char buf[32];
    std::strftime(buf, sizeof buf, "%Y-%m-%d %H-%M-%S", &local);
    return buf;
}

std::unique_ptr<MovieWriter> MovieWriter::create(const std::string&, uint32_t, uint32_t, std::string& error) {
    error = "movie recording is not available on Linux yet";
    return nullptr;
}

FrameScope::FrameScope() : token_(nullptr) {}
FrameScope::~FrameScope() = default;

}  // namespace sc::platform
