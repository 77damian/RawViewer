// =============================================================================
// RAW Image Viewer & Processor
// Architektura: SFML 3.1 + Dear ImGui + ImGui-SFML + LibRaw
// =============================================================================

#include <SFML/Graphics.hpp>
#include "imgui.h"
#include "imgui-SFML.h"
#include "ImGuiFileDialog.h"
#include "libraw/libraw.h"

#include <iostream>
#include <vector>
#include <string>
#include <filesystem>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>

namespace fs = std::filesystem;

// =============================================================================
// 1. STRUKTURY DANYCH I PARAMETRÓW
// =============================================================================

struct RawProcessParams {
    int   use_camera_wb = 1;     // 1 = pobierz balans bieli z aparatu, 0 = off
    int   use_auto_wb   = 0;     // 1 = automatyczny balans bieli
    float bright        = 1.0f;  // mnoznik jasnosci
    int   user_qual     = 3;     // demozaikowanie: 0=Linear, 1=VNG, 2=PPG, 3=AHD
    float gamma_power   = 2.222f;// gamma potega
    float gamma_slope   = 4.5f;  // nachylenie toe slope
    int   half_size     = 1;     // domyslnie wlaczony szybki podglad
    int   highlight     = 0;     // 0 = clip
    int   no_auto_bright = 1;    // 1 = reczna jasnosc
    int   output_color  = 1;     // 1 = sRGB
};

struct FileItem {
    std::string fullPath;
    std::string fileName;
    std::unique_ptr<sf::Texture> thumbTexture;
    bool isLoaded = false;
};

// =============================================================================
// 2. FUNKCJE PRZETWARZANIA RAW (LIBRAW)
// =============================================================================

// Rozpoznawanie plikow RAW
static bool isSupportedRaw(const fs::path& p) {
    if (!p.has_extension()) return false;
    std::string ext = p.extension().string();
    std::transform(ext.begin(), ext.end(), ext.begin(), ::tolower);
    return (ext == ".cr2" || ext == ".cr3" || ext == ".nef" ||
            ext == ".arw" || ext == ".dng" || ext == ".orf" ||
            ext == ".rw2" || ext == ".raf" || ext == ".pef" ||
            ext == ".raw");
}

// Bezpieczne ladowanie bufora pikseli do sf::Texture
static bool createTextureFromRgba(sf::Texture& texture, const std::vector<uint8_t>& rgba, unsigned int w, unsigned int h) {
    if (w == 0 || h == 0 || rgba.empty()) return false;
    try {
        sf::Image img;
        img.resize(sf::Vector2u(w, h), rgba.data());
        return texture.loadFromImage(img);
    } catch (const std::exception& e) {
        std::cerr << "Blad tworzenia tekstury: " << e.what() << std::endl;
        return false;
    }
}

// Ladowanie miniatury w malym, bezpiecznym formacie
static bool loadThumbnail(const std::string& path, sf::Texture& texture) {
    LibRaw raw;
    raw.imgdata.params.half_size = 1;
    raw.imgdata.params.user_qual = 0;
    raw.imgdata.params.output_bps = 8;
    raw.imgdata.params.use_camera_wb = 1;

    if (raw.open_file(path.c_str()) != LIBRAW_SUCCESS) {
        return false;
    }

    bool loaded = false;

    // Próba 1: miniatura z EXIF
    if (raw.unpack_thumb() == LIBRAW_SUCCESS) {
        int err = 0;
        libraw_processed_image_t* thumb = raw.dcraw_make_mem_thumb(&err);
        if (thumb && err == 0) {
            if (thumb->type == LIBRAW_IMAGE_JPEG && thumb->data_size > 0) {
                sf::Image sfImg;
                if (sfImg.loadFromMemory(thumb->data, thumb->data_size)) {
                    // Jesli miniatura w EXIF jest wielkim zdjeciem (jak w Sony ARW 4K), skalujemy w dol
                    sf::Vector2u origSz = sfImg.getSize();
                    if (origSz.x > 320 || origSz.y > 240) {
                        float scale = std::min(240.0f / origSz.x, 160.0f / origSz.y);
                        unsigned int nw = std::max(1u, (unsigned int)(origSz.x * scale));
                        unsigned int nh = std::max(1u, (unsigned int)(origSz.y * scale));

                        std::vector<uint8_t> downscaled((size_t)nw * nh * 4);
                        const uint8_t* srcPix = sfImg.getPixelsPtr();
                        for (unsigned int y = 0; y < nh; ++y) {
                            unsigned int sy = std::min((unsigned int)(y / scale), origSz.y - 1);
                            for (unsigned int x = 0; x < nw; ++x) {
                                unsigned int sx = std::min((unsigned int)(x / scale), origSz.x - 1);
                                size_t dstIdx = ((size_t)y * nw + x) * 4;
                                size_t srcIdx = ((size_t)sy * origSz.x + sx) * 4;
                                downscaled[dstIdx + 0] = srcPix[srcIdx + 0];
                                downscaled[dstIdx + 1] = srcPix[srcIdx + 1];
                                downscaled[dstIdx + 2] = srcPix[srcIdx + 2];
                                downscaled[dstIdx + 3] = srcPix[srcIdx + 3];
                            }
                        }
                        sf::Image smallImg;
                        smallImg.resize(sf::Vector2u(nw, nh), downscaled.data());
                        loaded = texture.loadFromImage(smallImg);
                    } else {
                        loaded = texture.loadFromImage(sfImg);
                    }
                }
            } else if (thumb->type == LIBRAW_IMAGE_BITMAP && thumb->colors == 3 && thumb->bits == 8) {
                std::vector<uint8_t> rgba((size_t)thumb->width * thumb->height * 4);
                for (size_t i = 0; i < (size_t)thumb->width * thumb->height; ++i) {
                    rgba[i * 4 + 0] = thumb->data[i * 3 + 0];
                    rgba[i * 4 + 1] = thumb->data[i * 3 + 1];
                    rgba[i * 4 + 2] = thumb->data[i * 3 + 2];
                    rgba[i * 4 + 3] = 255;
                }
                loaded = createTextureFromRgba(texture, rgba, thumb->width, thumb->height);
            }
            LibRaw::dcraw_clear_mem(thumb);
        }
    }
    raw.recycle();

    if (loaded) {
        texture.setSmooth(true);
        return true;
    }

    // Próba 2 (fallback): szybki dekod half_size w bardzo małej rozdzielczości
    LibRaw fastRaw;
    fastRaw.imgdata.params.half_size = 1;
    fastRaw.imgdata.params.user_qual = 0;
    fastRaw.imgdata.params.output_bps = 8;
    fastRaw.imgdata.params.use_camera_wb = 1;

    if (fastRaw.open_file(path.c_str()) != LIBRAW_SUCCESS) return false;
    if (fastRaw.unpack() != LIBRAW_SUCCESS) { fastRaw.recycle(); return false; }
    if (fastRaw.dcraw_process() != LIBRAW_SUCCESS) { fastRaw.recycle(); return false; }

    int err = 0;
    libraw_processed_image_t* img = fastRaw.dcraw_make_mem_image(&err);
    if (!img || err != 0) { fastRaw.recycle(); return false; }

    if (img->type == LIBRAW_IMAGE_BITMAP && img->colors >= 3 && img->bits == 8) {
        unsigned int origW = img->width;
        unsigned int origH = img->height;
        float scale = std::min(160.0f / origW, 120.0f / origH);
        unsigned int newW = std::max(1u, (unsigned int)(origW * scale));
        unsigned int newH = std::max(1u, (unsigned int)(origH * scale));

        std::vector<uint8_t> rgba((size_t)newW * newH * 4);
        for (unsigned int y = 0; y < newH; ++y) {
            unsigned int srcY = std::min((unsigned int)(y / scale), origH - 1);
            for (unsigned int x = 0; x < newW; ++x) {
                unsigned int srcX = std::min((unsigned int)(x / scale), origW - 1);
                size_t dst = ((size_t)y * newW + x) * 4;
                size_t src = ((size_t)srcY * origW + srcX) * img->colors;
                rgba[dst + 0] = img->data[src + 0];
                rgba[dst + 1] = img->data[src + 1];
                rgba[dst + 2] = img->data[src + 2];
                rgba[dst + 3] = 255;
            }
        }
        loaded = createTextureFromRgba(texture, rgba, newW, newH);
    }

    LibRaw::dcraw_clear_mem(img);
    fastRaw.recycle();
    if (loaded) texture.setSmooth(true);
    return loaded;
}

// Pelne wywolanie RAW i wpisanie do tekstury oraz wektora luminacji
static bool renderRawToTexture(const std::string& path, const RawProcessParams& params,
                               sf::Texture& outTexture, float outHist[256],
                               unsigned int& outW, unsigned int& outH) {
    std::fill(outHist, outHist + 256, 0.0f);
    LibRaw raw;

    auto& p = raw.imgdata.params;
    p.use_camera_wb  = params.use_camera_wb;
    p.use_auto_wb    = params.use_auto_wb;
    p.bright         = params.bright;
    p.user_qual      = params.user_qual;
    p.gamm[0]        = (params.gamma_power > 0.01f) ? (1.0 / params.gamma_power) : (1.0 / 2.222);
    p.gamm[1]        = params.gamma_slope;
    p.output_bps     = 8;
    p.half_size      = params.half_size;
    p.highlight      = params.highlight;
    p.no_auto_bright = params.no_auto_bright;
    p.output_color   = params.output_color;

    if (raw.open_file(path.c_str()) != LIBRAW_SUCCESS) return false;
    if (raw.unpack() != LIBRAW_SUCCESS) { raw.recycle(); return false; }
    if (raw.dcraw_process() != LIBRAW_SUCCESS) { raw.recycle(); return false; }

    int err = 0;
    libraw_processed_image_t* img = raw.dcraw_make_mem_image(&err);
    if (!img || err != 0) { raw.recycle(); return false; }

    bool ok = false;
    if (img->type == LIBRAW_IMAGE_BITMAP) {
        outW = img->width;
        outH = img->height;

        unsigned int maxGpu = sf::Texture::getMaximumSize();
        if (maxGpu == 0) maxGpu = 4096;

        float scale = 1.0f;
        if (outW > maxGpu || outH > maxGpu) {
            scale = std::min((float)maxGpu / outW, (float)maxGpu / outH);
        }

        unsigned int targetW = std::max(1u, (unsigned int)(outW * scale));
        unsigned int targetH = std::max(1u, (unsigned int)(outH * scale));

        std::vector<uint8_t> rgba((size_t)targetW * targetH * 4);

        if (img->bits == 8) {
            const uint8_t* src = img->data;
            int colors = img->colors;

            for (unsigned int y = 0; y < targetH; ++y) {
                unsigned int srcY = std::min((unsigned int)(y / scale), outH - 1);
                for (unsigned int x = 0; x < targetW; ++x) {
                    unsigned int srcX = std::min((unsigned int)(x / scale), outW - 1);
                    size_t dst = ((size_t)y * targetW + x) * 4;
                    size_t s = ((size_t)srcY * outW + srcX) * colors;

                    uint8_t r = (colors >= 3) ? src[s + 0] : src[s];
                    uint8_t g = (colors >= 3) ? src[s + 1] : src[s];
                    uint8_t b = (colors >= 3) ? src[s + 2] : src[s];

                    rgba[dst + 0] = r;
                    rgba[dst + 1] = g;
                    rgba[dst + 2] = b;
                    rgba[dst + 3] = 255;

                    int lum = (int)(0.299f * r + 0.587f * g + 0.114f * b);
                    lum = std::clamp(lum, 0, 255);
                    outHist[lum] += 1.0f;
                }
            }
        } else if (img->bits == 16) {
            const uint16_t* src = (const uint16_t*)img->data;
            int colors = img->colors;

            for (unsigned int y = 0; y < targetH; ++y) {
                unsigned int srcY = std::min((unsigned int)(y / scale), outH - 1);
                for (unsigned int x = 0; x < targetW; ++x) {
                    unsigned int srcX = std::min((unsigned int)(x / scale), outW - 1);
                    size_t dst = ((size_t)y * targetW + x) * 4;
                    size_t s = ((size_t)srcY * outW + srcX) * colors;

                    uint8_t r = (colors >= 3) ? (uint8_t)(src[s + 0] >> 8) : (uint8_t)(src[s] >> 8);
                    uint8_t g = (colors >= 3) ? (uint8_t)(src[s + 1] >> 8) : (uint8_t)(src[s] >> 8);
                    uint8_t b = (colors >= 3) ? (uint8_t)(src[s + 2] >> 8) : (uint8_t)(src[s] >> 8);

                    rgba[dst + 0] = r;
                    rgba[dst + 1] = g;
                    rgba[dst + 2] = b;
                    rgba[dst + 3] = 255;

                    int lum = (int)(0.299f * r + 0.587f * g + 0.114f * b);
                    lum = std::clamp(lum, 0, 255);
                    outHist[lum] += 1.0f;
                }
            }
        }

        // Normalizacja histogramu
        float maxH = 1.0f;
        for (int i = 0; i < 256; ++i) if (outHist[i] > maxH) maxH = outHist[i];
        for (int i = 0; i < 256; ++i) outHist[i] /= maxH;

        ok = createTextureFromRgba(outTexture, rgba, targetW, targetH);
        if (ok) outTexture.setSmooth(true);
    }

    LibRaw::dcraw_clear_mem(img);
    raw.recycle();
    return ok;
}

// Zapis do formatu TIFF
static bool exportToTiff(const std::string& inputRaw, const RawProcessParams& params, const std::string& outputTiff) {
    LibRaw raw;
    auto& p = raw.imgdata.params;
    p.use_camera_wb  = params.use_camera_wb;
    p.use_auto_wb    = params.use_auto_wb;
    p.bright         = params.bright;
    p.user_qual      = params.user_qual;
    p.gamm[0]        = (params.gamma_power > 0.01f) ? (1.0 / params.gamma_power) : (1.0 / 2.222);
    p.gamm[1]        = params.gamma_slope;
    p.output_bps     = 16;
    p.output_tiff    = 1;
    p.half_size      = 0; // pelna rozdzielczosc przy eksporcie
    p.highlight      = params.highlight;
    p.no_auto_bright = params.no_auto_bright;
    p.output_color   = params.output_color;

    if (raw.open_file(inputRaw.c_str()) != LIBRAW_SUCCESS) return false;
    if (raw.unpack() != LIBRAW_SUCCESS) { raw.recycle(); return false; }
    if (raw.dcraw_process() != LIBRAW_SUCCESS) { raw.recycle(); return false; }
    int ret = raw.dcraw_ppm_tiff_writer(outputTiff.c_str());
    raw.recycle();
    return (ret == LIBRAW_SUCCESS);
}

// =============================================================================
// 3. MAIN
// =============================================================================

int main() {
    sf::RenderWindow window(sf::VideoMode({1600, 900}), "RAW Image Processor (LibRaw + ImGui)");
    window.setFramerateLimit(60);

    if (!ImGui::SFML::Init(window)) {
        return -1;
    }

    ImGuiIO& io = ImGui::GetIO();

    std::string currentDirectory = "";
    std::vector<FileItem> fileItems;
    int selectedFileIndex = -1;

    // 3 Warianty parametrow
    RawProcessParams presets[3];
    int currentPresetIndex = 0;

    // Tekstury dla 3 wariantow
    sf::Texture mainTextures[3];
    bool textureLoaded[3] = {false, false, false};
    float histograms[3][256] = {};
    unsigned int imageWidths[3] = {};
    unsigned int imageHeights[3] = {};

    // Zoom & Pan
    float zoom = 1.0f;
    sf::Vector2f pan(0.0f, 0.0f);
    bool isDragging = false;
    sf::Vector2i lastDragPos;

    bool splitComparisonView = false;
    bool requestReprocess = false;
    std::string statusMsg = "";
    float statusTimer = 0.0f;

    const char* demosaicAlgorithms[] = {
        "0 - Linear", "1 - VNG", "2 - PPG", "3 - AHD", "4 - DCB", "11 - DHT", "12 - AAHD"
    };
    const int demosaicValues[] = { 0, 1, 2, 3, 4, 11, 12 };
    int selectedDemosaicIdx = 3;

    sf::Clock deltaClock;

    while (window.isOpen()) {
        while (const std::optional event = window.pollEvent()) {
            ImGui::SFML::ProcessEvent(window, *event);

            if (event->is<sf::Event::Closed>()) {
                window.close();
            }

            // Zoom kolkiem myszy
            if (const auto* wheel = event->getIf<sf::Event::MouseWheelScrolled>()) {
                if (!io.WantCaptureMouse) {
                    if (wheel->delta > 0) zoom *= 1.15f;
                    else if (wheel->delta < 0) zoom /= 1.15f;
                    zoom = std::clamp(zoom, 0.05f, 30.0f);
                }
            }

            // Pan myszka (prawy lub srodkowy przycisk)
            if (const auto* btn = event->getIf<sf::Event::MouseButtonPressed>()) {
                if (!io.WantCaptureMouse &&
                    (btn->button == sf::Mouse::Button::Right || btn->button == sf::Mouse::Button::Middle)) {
                    isDragging = true;
                    lastDragPos = sf::Mouse::getPosition(window);
                }
            }
            if (const auto* btn = event->getIf<sf::Event::MouseButtonReleased>()) {
                if (btn->button == sf::Mouse::Button::Right || btn->button == sf::Mouse::Button::Middle) {
                    isDragging = false;
                }
            }
            if (event->is<sf::Event::MouseMoved>()) {
                if (isDragging) {
                    sf::Vector2i currentPos = sf::Mouse::getPosition(window);
                    sf::Vector2i delta = currentPos - lastDragPos;
                    pan.x += static_cast<float>(delta.x);
                    pan.y += static_cast<float>(delta.y);
                    lastDragPos = currentPos;
                }
            }
        }

        sf::Time dt = deltaClock.restart();
        ImGui::SFML::Update(window, dt);

        if (statusTimer > 0.0f) statusTimer -= dt.asSeconds();

        // Wymiary okien
        ImGuiViewport* vp = ImGui::GetMainViewport();
        float fullW = vp->WorkSize.x;
        float fullH = vp->WorkSize.y;
        float topBarH = 135.0f;
        float rightPanelW = 360.0f;
        float mainAreaW = fullW - rightPanelW;
        float mainAreaH = fullH - topBarH;

        // =====================================================================
        // 1. GORNY PASEK MINIATUREK
        // =====================================================================
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y));
        ImGui::SetNextWindowSize(ImVec2(fullW, topBarH));
        ImGui::Begin("PasekMiniatur", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_HorizontalScrollbar);
        {
            if (ImGui::Button("Wybierz katalog ze zdjeciami RAW...")) {
                IGFD::FileDialogConfig config;
                config.path = currentDirectory.empty() ? "." : currentDirectory;
                config.flags = ImGuiFileDialogFlags_Modal;
                ImGuiFileDialog::Instance()->OpenDialog("ChooseFolderDlg", "Wybierz katalog", nullptr, config);
            }

            ImGui::SameLine();
            if (!currentDirectory.empty()) {
                ImGui::TextDisabled("Katalog: %s (%zu plikow)", currentDirectory.c_str(), fileItems.size());
            } else {
                ImGui::TextDisabled("Kliknij przycisk, aby wybrac folder ze zdjeciami RAW.");
            }

            ImGui::Separator();

            for (size_t i = 0; i < fileItems.size(); ++i) {
                auto& item = fileItems[i];

                char btnId[64];
                snprintf(btnId, sizeof(btnId), "thumb_%zu", i);

                bool isSelected = (static_cast<int>(i) == selectedFileIndex);
                if (isSelected) {
                    ImGui::PushStyleColor(ImGuiCol_Button, ImVec4(0.2f, 0.6f, 1.0f, 0.9f));
                }

                // Bezpieczne kafelki miniaturek ze skróconą nazwą i ikoną RAW
                std::string label = "[RAW]\n" + item.fileName.substr(0, 14);
                if (ImGui::Button(label.c_str(), ImVec2(100, 65))) {
                    selectedFileIndex = static_cast<int>(i);
                    requestReprocess = true;
                    zoom = 1.0f;
                    pan = sf::Vector2f(0.0f, 0.0f);
                }

                if (isSelected) {
                    ImGui::PopStyleColor();
                }

                if (ImGui::IsItemHovered()) {
                    ImGui::SetTooltip("%s\n(Kliknij, aby otworzyc i wywolac)", item.fileName.c_str());
                }

                if (i + 1 < fileItems.size()) {
                    ImGui::SameLine();
                }
            }
        }
        ImGui::End();

        // Dialog wyboru katalogu
        if (ImGuiFileDialog::Instance()->Display("ChooseFolderDlg", ImGuiWindowFlags_NoCollapse, ImVec2(600, 400))) {
            if (ImGuiFileDialog::Instance()->IsOk()) {
                currentDirectory = ImGuiFileDialog::Instance()->GetCurrentPath();
                std::cout << "[INFO] Wybrano katalog: " << currentDirectory << std::endl;
                fileItems.clear();
                selectedFileIndex = -1;

                try {
                    for (const auto& entry : fs::directory_iterator(currentDirectory)) {
                        if (entry.is_regular_file() && isSupportedRaw(entry.path())) {
                            FileItem item;
                            item.fullPath = entry.path().string();
                            item.fileName = entry.path().filename().string();
                            item.thumbTexture = std::make_unique<sf::Texture>();
                            item.isLoaded = false;
                            fileItems.push_back(std::move(item));
                        }
                    }
                    std::sort(fileItems.begin(), fileItems.end(), [](const FileItem& a, const FileItem& b) {
                        return a.fileName < b.fileName;
                    });
                    std::cout << "[INFO] Znaleziono plikow RAW: " << fileItems.size() << std::endl;
                } catch (const std::exception& e) {
                    std::cerr << "Blad odczytu katalogu: " << e.what() << std::endl;
                }
            }
            ImGuiFileDialog::Instance()->Close();
        }

        // =====================================================================
        // 2. PRAWA KOLUMNA (PARAMETRY, PRESETY, HISTOGRAM, EKSPORT)
        // =====================================================================
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x + mainAreaW, vp->WorkPos.y + topBarH));
        ImGui::SetNextWindowSize(ImVec2(rightPanelW, mainAreaH));
        ImGui::Begin("Parametry i Histogram", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize | ImGuiWindowFlags_NoMove);
        {
            ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "PARAMETRY LIBRAW");
            ImGui::Separator();

            // Zakladki 3 wariantow (Wymaganie rozszerzone)
            if (ImGui::BeginTabBar("PresetTabs")) {
                for (int p = 0; p < 3; ++p) {
                    char tabName[32];
                    snprintf(tabName, sizeof(tabName), "Wariant %d", p + 1);
                    if (ImGui::BeginTabItem(tabName)) {
                        if (currentPresetIndex != p) {
                            currentPresetIndex = p;
                            if (selectedFileIndex >= 0 && !splitComparisonView) {
                                requestReprocess = true;
                            }
                        }
                        ImGui::EndTabItem();
                    }
                }
                ImGui::EndTabBar();
            }

            RawProcessParams& curP = presets[currentPresetIndex];

            ImGui::Spacing();
            if (ImGui::Checkbox("Balans bieli aparatu (Camera WB)", (bool*)&curP.use_camera_wb)) {
                if (curP.use_camera_wb) curP.use_auto_wb = 0;
                requestReprocess = true;
            }
            if (ImGui::Checkbox("Automatyczny balans bieli (Auto WB)", (bool*)&curP.use_auto_wb)) {
                if (curP.use_auto_wb) curP.use_camera_wb = 0;
                requestReprocess = true;
            }

            ImGui::Spacing();
            if (ImGui::SliderFloat("Jasnosc (Exposure)", &curP.bright, 0.2f, 4.0f, "%.2f")) {
                requestReprocess = true;
            }

            for (int i = 0; i < 7; ++i) {
                if (demosaicValues[i] == curP.user_qual) {
                    selectedDemosaicIdx = i;
                    break;
                }
            }
            if (ImGui::Combo("Demozaikowanie", &selectedDemosaicIdx, demosaicAlgorithms, 7)) {
                curP.user_qual = demosaicValues[selectedDemosaicIdx];
                requestReprocess = true;
            }

            if (ImGui::SliderFloat("Gamma Power", &curP.gamma_power, 1.0f, 3.0f, "%.2f")) {
                requestReprocess = true;
            }
            if (ImGui::SliderFloat("Gamma Toe Slope", &curP.gamma_slope, 0.0f, 10.0f, "%.1f")) {
                requestReprocess = true;
            }

            const char* highlightModes[] = { "0 - Obcinanie (Clip)", "1 - Brak obcinania", "2 - Mieszanie (Blend)" };
            if (ImGui::Combo("Swiatla", &curP.highlight, highlightModes, 3)) {
                requestReprocess = true;
            }

            if (ImGui::Checkbox("Szybki podglad (1/2 rozdzielczosci)", (bool*)&curP.half_size)) {
                requestReprocess = true;
            }

            ImGui::Spacing();
            ImGui::Checkbox("Widok porownawczy 3 wariantow naraz", &splitComparisonView);

            if (ImGui::Button("Wywolaj ponownie", ImVec2(-1, 30))) {
                requestReprocess = true;
            }

            ImGui::Separator();
            ImGui::Spacing();

            // Histogram luminacji
            ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "HISTOGRAM LUMINACJI");
            if (textureLoaded[currentPresetIndex]) {
                ImGui::PlotHistogram("##lum_hist", histograms[currentPresetIndex], 256, 0, nullptr, 0.0f, 1.0f, ImVec2(-1, 100));
            } else {
                ImGui::TextDisabled("Wybierz zdjecie, aby zobaczyc histogram.");
            }

            ImGui::Separator();
            ImGui::Spacing();

            // Eksport do pliku
            ImGui::TextColored(ImVec4(0.4f, 0.8f, 1.0f, 1.0f), "EKSPORT");
            if (ImGui::Button("Zapisz jako TIFF (16-bit)...", ImVec2(-1, 28))) {
                if (selectedFileIndex >= 0 && selectedFileIndex < (int)fileItems.size()) {
                    IGFD::FileDialogConfig config;
                    config.path = currentDirectory;
                    ImGuiFileDialog::Instance()->OpenDialog("SaveTiffDlg", "Zapisz TIFF", ".tiff,.tif", config);
                }
            }

            if (ImGui::Button("Zapisz jako PNG...", ImVec2(-1, 28))) {
                if (selectedFileIndex >= 0 && textureLoaded[currentPresetIndex]) {
                    IGFD::FileDialogConfig config;
                    config.path = currentDirectory;
                    ImGuiFileDialog::Instance()->OpenDialog("SavePngDlg", "Zapisz PNG", ".png", config);
                }
            }

            if (statusTimer > 0.0f) {
                ImGui::Spacing();
                ImGui::TextColored(ImVec4(0.2f, 1.0f, 0.3f, 1.0f), "%s", statusMsg.c_str());
            }

            if (textureLoaded[currentPresetIndex]) {
                ImGui::Separator();
                ImGui::TextDisabled("Rozdzielczosc: %u x %u", imageWidths[currentPresetIndex], imageHeights[currentPresetIndex]);
                ImGui::TextDisabled("Zoom: %.0f%%", zoom * 100.0f);
            }
        }
        ImGui::End();

        // Obsluga dialogu zapisu TIFF
        if (ImGuiFileDialog::Instance()->Display("SaveTiffDlg", ImGuiWindowFlags_NoCollapse, ImVec2(500, 350))) {
            if (ImGuiFileDialog::Instance()->IsOk()) {
                std::string outPath = ImGuiFileDialog::Instance()->GetFilePathName();
                if (exportToTiff(fileItems[selectedFileIndex].fullPath, presets[currentPresetIndex], outPath)) {
                    statusMsg = "Poprawnie zapisano plik TIFF!";
                } else {
                    statusMsg = "Blad zapisu pliku TIFF.";
                }
                statusTimer = 4.0f;
            }
            ImGuiFileDialog::Instance()->Close();
        }

        // Obsluga dialogu zapisu PNG
        if (ImGuiFileDialog::Instance()->Display("SavePngDlg", ImGuiWindowFlags_NoCollapse, ImVec2(500, 350))) {
            if (ImGuiFileDialog::Instance()->IsOk()) {
                std::string outPath = ImGuiFileDialog::Instance()->GetFilePathName();
                sf::Image sfImg = mainTextures[currentPresetIndex].copyToImage();
                if (sfImg.saveToFile(outPath)) {
                    statusMsg = "Poprawnie zapisano plik PNG!";
                } else {
                    statusMsg = "Blad zapisu pliku PNG.";
                }
                statusTimer = 4.0f;
            }
            ImGuiFileDialog::Instance()->Close();
        }

        // =====================================================================
        // WYWOLANIE ZDJECIA W TLE
        // =====================================================================
        if (requestReprocess && selectedFileIndex >= 0 && selectedFileIndex < (int)fileItems.size()) {
            requestReprocess = false;
            const std::string& rawPath = fileItems[selectedFileIndex].fullPath;

            if (splitComparisonView) {
                for (int p = 0; p < 3; ++p) {
                    textureLoaded[p] = renderRawToTexture(rawPath, presets[p], mainTextures[p],
                                                          histograms[p], imageWidths[p], imageHeights[p]);
                }
            } else {
                int p = currentPresetIndex;
                textureLoaded[p] = renderRawToTexture(rawPath, presets[p], mainTextures[p],
                                                      histograms[p], imageWidths[p], imageHeights[p]);
            }
        }

        // =====================================================================
        // 3. GLOWNY OBSZAR PODGLADU (ZOOM & PAN)
        // =====================================================================
        ImGui::SetNextWindowPos(ImVec2(vp->WorkPos.x, vp->WorkPos.y + topBarH));
        ImGui::SetNextWindowSize(ImVec2(mainAreaW, mainAreaH));
        ImGui::Begin("GlownyPodglad", nullptr,
                     ImGuiWindowFlags_NoTitleBar | ImGuiWindowFlags_NoResize |
                     ImGuiWindowFlags_NoMove | ImGuiWindowFlags_HorizontalScrollbar);
        {
            if (selectedFileIndex < 0) {
                ImGui::SetCursorPos(ImVec2(mainAreaW * 0.35f, mainAreaH * 0.45f));
                ImGui::Text("Wybierz katalog i kliknij zdjecie RAW na gornym pasku.");
            } else if (splitComparisonView) {
                ImVec2 avail = ImGui::GetContentRegionAvail();
                float singleW = (avail.x - 20.0f) / 3.0f;

                for (int p = 0; p < 3; ++p) {
                    if (p > 0) ImGui::SameLine();

                    ImGui::BeginChild(p + 50, ImVec2(singleW, avail.y), true, ImGuiWindowFlags_HorizontalScrollbar);
                    ImGui::Text("Wariant %d", p + 1);
                    ImGui::Separator();

                    if (textureLoaded[p]) {
                        sf::Vector2u sz = mainTextures[p].getSize();
                        float drawW = sz.x * zoom * 0.33f;
                        float drawH = sz.y * zoom * 0.33f;
                        ImVec2 curPos = ImGui::GetCursorPos();
                        ImGui::SetCursorPos(ImVec2(curPos.x + pan.x, curPos.y + pan.y));
                        ImGui::Image(mainTextures[p], sf::Vector2f(drawW, drawH));
                    } else {
                        ImGui::TextDisabled("Ladowanie wariantu...");
                    }
                    ImGui::EndChild();
                }
            } else {
                int p = currentPresetIndex;
                if (textureLoaded[p]) {
                    sf::Vector2u sz = mainTextures[p].getSize();
                    float drawW = (float)sz.x * zoom;
                    float drawH = (float)sz.y * zoom;

                    ImVec2 curPos = ImGui::GetCursorPos();
                    ImGui::SetCursorPos(ImVec2(curPos.x + pan.x, curPos.y + pan.y));
                    ImGui::Image(mainTextures[p], sf::Vector2f(drawW, drawH));
                } else {
                    ImGui::SetCursorPos(ImVec2(mainAreaW * 0.45f, mainAreaH * 0.45f));
                    ImGui::Text("Wywolywanie obrazu RAW...");
                }
            }
        }
        ImGui::End();

        window.clear(sf::Color(25, 25, 25));
        ImGui::SFML::Render(window);
        window.display();
    }

    ImGui::SFML::Shutdown();
    return 0;
}
