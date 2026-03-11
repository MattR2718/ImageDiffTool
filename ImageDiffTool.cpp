// ImageDiffTool.cpp : Defines the entry point for the application.
//

#include "ImageDiffTool.h"

#include "imgui.h"
#include "imgui_impl_glfw.h"
#include "imgui_impl_opengl3.h"
#include <GLFW/glfw3.h>
#include <iostream>
#include <vector>
#include <string>
#include <fstream>
#include <sstream>
#include <algorithm>
#include <cmath>

#include <cxxopts.hpp>

#define STB_IMAGE_IMPLEMENTATION
#include "stb_image.h"

struct LogData {
    int x, y;
    std::string data;
};

// Global Application State

// Texture for the first and second images
GLuint img1Tex, img2Tex;
int img1W, img1H, img2W, img2H;

// Data storage
std::vector<LogData> logData;
std::vector<LogData> filteredLogData;

// CPU pixel storage for diff calculations and exact color readouts
std::vector<unsigned char> img1Pixels;
std::vector<unsigned char> img2Pixels;
struct DiffPixel {
    int x, y;
};
std::vector<DiffPixel> differences;

// Diff visualization state
bool showOnlyDifferences = false;
GLuint diffTex = 0;

// Tolerance for pixel differences (0 = exact match, higher = more leniency)
int diffTolerance = 0;
int lastTolerance = -1;

// Shared state for synchronized zooming and panning
float sharedScale = 1.0f;
ImVec2 sharedOffset = { 0.0f, 0.0f };
int selectedX = -1;
int selectedY = -1;

// Helper to center the camera on a specific pixel
void centerCameraOnPixel(int x, int y, ImVec2 canvasSize) {
    sharedOffset.x = (canvasSize.x * 0.5f) - (x * sharedScale);
    sharedOffset.y = (canvasSize.y * 0.5f) - (y * sharedScale);
}

// Load data from csv log file (format: x,y,data)
void loadLogData(const std::string& filename) {
    std::ifstream file(filename);
    if (!file.is_open()) return;
    std::string line;
    while (std::getline(file, line)) {
        std::stringstream ss(line);
        std::string xStr, yStr, data;
        if (std::getline(ss, xStr, ',') && std::getline(ss, yStr, ',')) {
            std::getline(ss, data);
            logData.push_back({ std::stoi(xStr), std::stoi(yStr), data });
        }
    }
}

// Filter log data based on selected pixel
void filterLogData(int x, int y) {
    filteredLogData.clear();
    for (const auto& log : logData) {
        if (log.x == x && log.y == y) {
            filteredLogData.push_back(log);
        }
    }
}

// Load an image file into an OpenGL texture and also store pixel data in CPU memory
bool loadTexture(const std::string& filename, GLuint& textureId, int& width, int& height, std::vector<unsigned char>& pixelBuffer) {
    // Load data
    unsigned char* data = stbi_load(filename.c_str(), &width, &height, nullptr, 4);
    if (!data) return false;

    // Store pixel data in CPU memory for later use
    pixelBuffer.assign(data, data + (width * height * 4));

    // Create 2D texture
    glGenTextures(1, &textureId);
    glBindTexture(GL_TEXTURE_2D, textureId);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST); // Nearest neighbor for pixel art/sharp pixels
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, width, height, 0, GL_RGBA, GL_UNSIGNED_BYTE, data);
    stbi_image_free(data);
    return true;
}

// Reusable function to draw a zoomable, pannable image pane
void DrawInteractiveImage(const char* label, GLuint texture, int width, int height) {
    ImGui::PushID(label);
    ImGui::Text("%s", label);

    // Create an interactive canvas
    ImVec2 canvas_p0 = ImGui::GetCursorScreenPos();
    ImVec2 canvas_sz = ImGui::GetContentRegionAvail();
    if (canvas_sz.x < 50.0f) canvas_sz.x = 50.0f;
    if (canvas_sz.y < 50.0f) canvas_sz.y = 50.0f;

    // Use invisible button to capture mouse events
    ImGui::InvisibleButton("canvas", canvas_sz, ImGuiButtonFlags_MouseButtonLeft | ImGuiButtonFlags_MouseButtonRight);
    bool is_hovered = ImGui::IsItemHovered();
    bool is_active = ImGui::IsItemActive();
    ImGuiIO& io = ImGui::GetIO();

    // Handle Zooming (Mouse Wheel)
    if (is_hovered && io.MouseWheel != 0.0f) {
        ImVec2 mouse_pos_in_canvas = ImVec2(io.MousePos.x - canvas_p0.x, io.MousePos.y - canvas_p0.y);
        float oldScale = sharedScale;
        sharedScale *= powf(1.1f, io.MouseWheel);
        sharedScale = std::clamp(sharedScale, 0.1f, 100.0f); // Limits zoom out/in

        // Math to keep the pixel under the mouse centered while zooming
        ImVec2 mouse_pos_in_image = ImVec2((mouse_pos_in_canvas.x - sharedOffset.x) / oldScale,
            (mouse_pos_in_canvas.y - sharedOffset.y) / oldScale);
        sharedOffset.x = mouse_pos_in_canvas.x - mouse_pos_in_image.x * sharedScale;
        sharedOffset.y = mouse_pos_in_canvas.y - mouse_pos_in_image.y * sharedScale;
    }

    // Handle Panning (Right Click Drag)
    if (is_active && ImGui::IsMouseDragging(ImGuiMouseButton_Right)) {
        sharedOffset.x += io.MouseDelta.x;
        sharedOffset.y += io.MouseDelta.y;
    }

    // Handle Pixel Clicking (Left Click)
    if (is_hovered && ImGui::IsMouseClicked(ImGuiMouseButton_Left)) {
        ImVec2 mouse_pos_in_canvas = ImVec2(io.MousePos.x - canvas_p0.x, io.MousePos.y - canvas_p0.y);
        float px = (mouse_pos_in_canvas.x - sharedOffset.x) / sharedScale;
        float py = (mouse_pos_in_canvas.y - sharedOffset.y) / sharedScale;

        if (px >= 0 && px < width && py >= 0 && py < height) {
            selectedX = static_cast<int>(px);
            selectedY = static_cast<int>(py);
            filterLogData(selectedX, selectedY);
        }
    }

    // Draw the canvas background and image
    ImDrawList* draw_list = ImGui::GetWindowDrawList();
    draw_list->AddRectFilled(canvas_p0, ImVec2(canvas_p0.x + canvas_sz.x, canvas_p0.y + canvas_sz.y), IM_COL32(30, 30, 30, 255));
    draw_list->PushClipRect(canvas_p0, ImVec2(canvas_p0.x + canvas_sz.x, canvas_p0.y + canvas_sz.y), true);

    ImVec2 img_p_min = ImVec2(canvas_p0.x + sharedOffset.x, canvas_p0.y + sharedOffset.y);
    ImVec2 img_p_max = ImVec2(img_p_min.x + width * sharedScale, img_p_min.y + height * sharedScale);

    // Draw texture
    draw_list->AddImage((ImTextureID)(intptr_t)texture, img_p_min, img_p_max);

    // Draw magenta highlight on selected pixel
    if (selectedX >= 0 && selectedY >= 0) {
        ImVec2 sel_p_min = ImVec2(img_p_min.x + selectedX * sharedScale, img_p_min.y + selectedY * sharedScale);
        ImVec2 sel_p_max = ImVec2(sel_p_min.x + sharedScale, sel_p_min.y + sharedScale);

        // Ensure the border thickness scales nicely or stays at least 1 pixel thick
        float thickness = std::max(1.0f, sharedScale * 0.1f);
        draw_list->AddRect(sel_p_min, sel_p_max, IM_COL32(255, 0, 255, 255), 0.0f, 0, thickness);
    }

    draw_list->PopClipRect();
    ImGui::PopID();
}

// Calculate the difference between two images and store the coordinates of mismatched pixels
// create a diff texture for visualization
void computeDifferences() {
    differences.clear();

    int minW = std::min(img1W, img2W);
    int minH = std::min(img1H, img2H);
    std::vector<unsigned char> diffBuffer(minW * minH * 4, 0);

    for (int y = 0; y < minH; ++y) {
        for (int x = 0; x < minW; ++x) {
            int idx1 = (y * img1W + x) * 4;
            int idx2 = (y * img2W + x) * 4;
            int idxDiff = (y * minW + x) * 4;

            diffBuffer[idxDiff + 3] = 255;

            // Calculate absolute difference for each channel
            int rDiff = std::abs(img1Pixels[idx1] - img2Pixels[idx2]);
            int gDiff = std::abs(img1Pixels[idx1 + 1] - img2Pixels[idx2 + 1]);
            int bDiff = std::abs(img1Pixels[idx1 + 2] - img2Pixels[idx2 + 2]);

            // Only a mismatch if the difference is greater than the tolerance
            if (rDiff > diffTolerance || gDiff > diffTolerance || bDiff > diffTolerance) {
                differences.push_back({ x, y });

                diffBuffer[idxDiff + 0] = 255;
                diffBuffer[idxDiff + 1] = 0;
                diffBuffer[idxDiff + 2] = 255;
            }
        }
    }

    // Create a texture for visualizing differences
    if (diffTex == 0) {
        glGenTextures(1, &diffTex);
    }
    glBindTexture(GL_TEXTURE_2D, diffTex);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MIN_FILTER, GL_NEAREST);
    glTexParameteri(GL_TEXTURE_2D, GL_TEXTURE_MAG_FILTER, GL_NEAREST);
    glTexImage2D(GL_TEXTURE_2D, 0, GL_RGBA, minW, minH, 0, GL_RGBA, GL_UNSIGNED_BYTE, diffBuffer.data());
}


void render() {
    // Start new ImGui frame
    ImGui_ImplOpenGL3_NewFrame();
    ImGui_ImplGlfw_NewFrame();
    ImGui::NewFrame();

    // Setup full-screen window
    ImGui::SetNextWindowPos(ImVec2(0, 0));
    ImGui::SetNextWindowSize(ImGui::GetIO().DisplaySize);
    ImGuiWindowFlags flags = ImGuiWindowFlags_NoDecoration | ImGuiWindowFlags_NoMove | ImGuiWindowFlags_NoSavedSettings;

    ImGui::Begin("Main Window", nullptr, flags);

    // Create a 3-column layout
    if (ImGui::BeginTable("Split", 3, ImGuiTableFlags_BordersInnerV | ImGuiTableFlags_Resizable)) {

        // Column 1: Image 1
        ImGui::TableNextColumn();
        GLuint tex1 = showOnlyDifferences ? diffTex : img1Tex;
        DrawInteractiveImage("Image 1 (Right-click drag to pan, scroll to zoom)", tex1, img1W, img1H);

        // Column 2: Image 2
        ImGui::TableNextColumn();
        GLuint tex2 = showOnlyDifferences ? diffTex : img2Tex;
        DrawInteractiveImage("Image 2", tex2, img2W, img2H);

        // Column 3: Log Data
        ImGui::TableNextColumn();
        ImGui::Text("Log Data");
        if (selectedX != -1 && selectedY != -1) { // If have selected a valid pixel
            ImGui::TextColored(ImVec4(1, 0, 0, 1), "Selected Pixel: (%d, %d)", selectedX, selectedY);

            // Helper lambda to grab the 0-255 byte values
            auto getRawColor = [](const std::vector<unsigned char>& pixels, int w, int h, int x, int y, int& r, int& g, int& b) {
                if (x < 0 || x >= w || y < 0 || y >= h || pixels.empty()) { r = g = b = 0; return; }
                int idx = (y * w + x) * 4;
                r = pixels[idx];
                g = pixels[idx + 1];
                b = pixels[idx + 2];
                };

            int r1, g1, b1, r2, g2, b2;
            getRawColor(img1Pixels, img1W, img1H, selectedX, selectedY, r1, g1, b1);
            getRawColor(img2Pixels, img2W, img2H, selectedX, selectedY, r2, g2, b2);

            // Display Image 1 Color
            ImGui::Text("Image 1:");
            ImGui::SameLine(100);
            ImGui::ColorButton("Img1Col", ImVec4(r1 / 255.f, g1 / 255.f, b1 / 255.f, 1.f), ImGuiColorEditFlags_NoTooltip);
            ImGui::SameLine();
            ImGui::Text("R:%3d G:%3d B:%3d", r1, g1, b1); // Prints exact integer 0-255

            // Display Image 2 Color
            ImGui::Text("Image 2:");
            ImGui::SameLine(100);
            ImGui::ColorButton("Img2Col", ImVec4(r2 / 255.f, g2 / 255.f, b2 / 255.f, 1.f), ImGuiColorEditFlags_NoTooltip);
            ImGui::SameLine();
            ImGui::Text("R:%3d G:%3d B:%3d", r2, g2, b2); // Prints exact integer 0-255
        }
        ImGui::Separator();

        // Toggle difference texture
        ImGui::Checkbox("Show Only Differences", &showOnlyDifferences);
        // Slider to adjust tolerance
        ImGui::SliderInt("Error Tolerance", &diffTolerance, 0, 5);
        if (diffTolerance != lastTolerance) {
            computeDifferences();
            lastTolerance = diffTolerance;
        }

        ImGui::Text("Mismatched Pixels: %zu", differences.size());

        // A scrollable child window for the list
        ImGui::BeginChild("DiffList", ImVec2(0, 150), true);

        // Clipper only renders the visible portion of the list for performance with large lists
        ImGuiListClipper clipper;
        clipper.Begin(differences.size());
        while (clipper.Step()) {
            for (int i = clipper.DisplayStart; i < clipper.DisplayEnd; i++) {
                const auto& dp = differences[i];
                char label[64];
                snprintf(label, sizeof(label), "Mismatch at (%d, %d)", dp.x, dp.y);

                // Check if user clicks item in the list, select that pixel
                if (ImGui::Selectable(label, (selectedX == dp.x && selectedY == dp.y))) {
                    selectedX = dp.x;
                    selectedY = dp.y;
                    filterLogData(selectedX, selectedY);

                    // Pan the view to center on this pixel
                    ImVec2 canvas_sz = ImGui::GetContentRegionAvail(); // Approximate
                    centerCameraOnPixel(dp.x, dp.y, ImVec2(ImGui::GetWindowWidth() / 3.0f, ImGui::GetWindowHeight()));
                }
            }
        }
        ImGui::EndChild();
        ImGui::Separator();

        // Scrollable region for log text
        ImGui::BeginChild("LogScroll");
        if (!filteredLogData.empty()) {
            for (const auto& log : filteredLogData) {
                ImGui::TextWrapped("%s", log.data.c_str());
            }
        }
        else {
            if (logData.empty()) {
                ImGui::TextDisabled("No log file was loaded.");
            }
            else {
                ImGui::TextDisabled("Click a pixel on the images\nto view corresponding data.");
            }
        }
        ImGui::EndChild();

        ImGui::EndTable();
    }

    ImGui::End();

    ImGui::Render();
    ImGui_ImplOpenGL3_RenderDrawData(ImGui::GetDrawData());
}

int main(int argc, char** argv) {
    // Setup Command Line Options
    cxxopts::Options options("ImageDiffTool", "A visual diff tool for rasterized images.");

    options.add_options()
        ("1,image1", "First Image (Reference)", cxxopts::value<std::string>())
        ("2,image2", "Second Image (Test)", cxxopts::value<std::string>())
        ("l,log", "Optional Log CSV File", cxxopts::value<std::string>())
        ("h,help", "Print usage");

    // Allow positional arguments
    options.parse_positional({ "image1", "image2" });

    auto result = options.parse(argc, argv);

    // If help or missing an image, print usage and exit
    if (result.count("help") || !result.count("image1") || !result.count("image2")) {
        std::cout << options.help() << std::endl;
        std::cout << "Usage Example:\n";
        std::cout << "  ImageDiffTool image1.bmp image2.bmp --log log.csv\n";
        return 0;
    }

    // Fetch file paths from command line
    std::string img1Path = result["image1"].as<std::string>();
    std::string img2Path = result["image2"].as<std::string>();
    std::string logPath = result.count("log") ? result["log"].as<std::string>() : "";

    // GLFW and ImGui Initialization
    if (!glfwInit()) return -1;
    glfwWindowHint(GLFW_CONTEXT_VERSION_MAJOR, 3);
    glfwWindowHint(GLFW_CONTEXT_VERSION_MINOR, 3);
    glfwWindowHint(GLFW_OPENGL_PROFILE, GLFW_OPENGL_CORE_PROFILE);

    // Create window
    GLFWwindow* window = glfwCreateWindow(1280, 720, "Raster Diff Tool", nullptr, nullptr);
    if (!window) {
        glfwTerminate();
        return -1;
    }
    glfwMakeContextCurrent(window);

    // Setup ImGui context
    IMGUI_CHECKVERSION();
    ImGui::CreateContext();
    ImGui::StyleColorsDark();
    ImGui_ImplGlfw_InitForOpenGL(window, true);
    ImGui_ImplOpenGL3_Init("#version 130");

    // Load Dynamic Data
    if (!loadTexture(img1Path, img1Tex, img1W, img1H, img1Pixels)) {
        std::cerr << "ERROR: Failed to load Image 1 at: " << img1Path << "\n";
        return -1;
    }

    if (!loadTexture(img2Path, img2Tex, img2W, img2H, img2Pixels)) {
        std::cerr << "ERROR: Failed to load Image 2 at: " << img2Path << "\n";
        return -1;
    }

    if (!logPath.empty()) {
        loadLogData(logPath);
    }
    else {
        std::cout << "No log file provided. Skipping log loading.\n";
    }

    computeDifferences();

    // Center images initially
    sharedOffset = ImVec2(50.0f, 50.0f);

    // Main Render Loop
    while (!glfwWindowShouldClose(window)) {
        glfwPollEvents();
        glClearColor(0.1f, 0.1f, 0.1f, 1.0f);
        glClear(GL_COLOR_BUFFER_BIT);

        render();

        glfwSwapBuffers(window);
    }

    // Cleanup
    ImGui_ImplOpenGL3_Shutdown();
    ImGui_ImplGlfw_Shutdown();
    ImGui::DestroyContext();
    glfwDestroyWindow(window);
    glfwTerminate();

    return 0;
}