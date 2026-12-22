#include "opencv_wrapper.h"

#include <opencv2/opencv.hpp>
#include <cstdio>
#include <algorithm>
#include <cmath>
#include <cstring>
#include <string>

static const char *class_name(int class_id)
{
    static const char *names[] = {"eye_open", "eye_closed", "mouth_open"};
    if (class_id < 0 || class_id >= 3)
        return "unknown";
    return names[class_id];
}

static cv::Scalar class_color_rgb(int class_id)
{
    /* cv::Mat stores RGB here, so Scalar order is R, G, B. */
    switch (class_id) {
    case 0: return cv::Scalar(40, 220, 40);   // eye_open: green
    case 1: return cv::Scalar(255, 80, 40);   // eye_closed: red/orange
    case 2: return cv::Scalar(40, 180, 255);  // mouth_open: blue/yellow tint in RGB
    default: return cv::Scalar(230, 230, 230);
    }
}

static void draw_boxes(cv::Mat &image,
                       const detection_t *detections,
                       int count)
{
    int i;

    for (i = 0; detections && i < count; ++i) {
        int x1 = std::max(0, std::min(image.cols - 1,
                                     (int)std::lround(detections[i].x1)));
        int y1 = std::max(0, std::min(image.rows - 1,
                                     (int)std::lround(detections[i].y1)));
        int x2 = std::max(0, std::min(image.cols - 1,
                                     (int)std::lround(detections[i].x2)));
        int y2 = std::max(0, std::min(image.rows - 1,
                                     (int)std::lround(detections[i].y2)));

        if (x2 <= x1 || y2 <= y1)
            continue;

        cv::Scalar color = class_color_rgb(detections[i].class_id);
        char label[96];
        int baseline = 0;
        cv::Size text_size;

        std::snprintf(label, sizeof(label), "%s %.2f",
                      class_name(detections[i].class_id),
                      detections[i].confidence);

        cv::rectangle(image, cv::Point(x1, y1), cv::Point(x2, y2), color, 2);
        text_size = cv::getTextSize(label, cv::FONT_HERSHEY_SIMPLEX,
                                    0.45, 1, &baseline);

        int text_y = y1 - 5;
        if (text_y - text_size.height < 0)
            text_y = std::min(image.rows - 1, y1 + text_size.height + 8);

        cv::rectangle(image,
                      cv::Point(x1, text_y - text_size.height - 4),
                      cv::Point(std::min(image.cols - 1, x1 + text_size.width + 4),
                                text_y + baseline),
                      color, cv::FILLED);
        cv::putText(image, label, cv::Point(x1 + 2, text_y - 2),
                    cv::FONT_HERSHEY_SIMPLEX, 0.45,
                    cv::Scalar(0, 0, 0), 1, cv::LINE_AA);
    }
}

extern "C" int opencv_nv12_to_rgb(const uint8_t *nv12_data,
                                  int width,
                                  int height,
                                  uint8_t *rgb_data)
{
    if (!nv12_data || !rgb_data || width <= 0 || height <= 0 ||
        (width & 1) || (height & 1))
        return -1;

    try {
        cv::Mat nv12(height * 3 / 2, width, CV_8UC1,
                     const_cast<uint8_t *>(nv12_data));
        cv::Mat rgb;
        cv::cvtColor(nv12, rgb, cv::COLOR_YUV2RGB_NV12);

        if (!rgb.isContinuous())
            rgb = rgb.clone();

        std::memcpy(rgb_data, rgb.data,
                    (size_t)width * (size_t)height * 3U);
        return 0;
    } catch (const cv::Exception &e) {
        std::fprintf(stderr, "OpenCV NV12 conversion error: %s\n", e.what());
        return -1;
    }
}

extern "C" int opencv_draw_detections_rgb(uint8_t *rgb_data,
                                          int width,
                                          int height,
                                          const detection_t *detections,
                                          int count,
                                          const char *state_text)
{
    if (!rgb_data || width <= 0 || height <= 0 || count < 0)
        return -1;

    try {
        cv::Mat image(height, width, CV_8UC3, rgb_data);
        draw_boxes(image, detections, count);

        if (state_text && state_text[0] != '\0') {
            const int font = cv::FONT_HERSHEY_SIMPLEX;
            const double scale = 0.65;
            const int thickness = 2;
            int baseline = 0;
            cv::Size text_size = cv::getTextSize(state_text, font, scale,
                                                thickness, &baseline);
            cv::Rect bg(8, 8,
                        std::min(width - 16, text_size.width + 20),
                        std::min(height - 16, text_size.height + baseline + 16));
            if (bg.width > 0 && bg.height > 0) {
                cv::rectangle(image, bg, cv::Scalar(20, 20, 20), cv::FILLED);
                cv::putText(image, state_text,
                            cv::Point(bg.x + 10, bg.y + text_size.height + 5),
                            font, scale, cv::Scalar(255, 255, 255),
                            thickness, cv::LINE_AA);
            }
        }
        return 0;
    } catch (const cv::Exception &e) {
        std::fprintf(stderr, "OpenCV drawing error: %s\n", e.what());
        return -1;
    }
}

extern "C" int opencv_draw_detections(const uint8_t *rgb_data,
                                      int width,
                                      int height,
                                      const detection_t *detections,
                                      int count,
                                      const char *filename)
{
    if (!rgb_data || !filename || width <= 0 || height <= 0 || count < 0)
        return -1;

    try {
        cv::Mat image(height, width, CV_8UC3,
                      const_cast<uint8_t *>(rgb_data));
        cv::Mat output = image.clone();
        draw_boxes(output, detections, count);

        cv::Mat bgr;
        cv::cvtColor(output, bgr, cv::COLOR_RGB2BGR);
        return cv::imwrite(filename, bgr) ? 0 : -1;
    } catch (const cv::Exception &e) {
        std::fprintf(stderr, "OpenCV snapshot error: %s\n", e.what());
        return -1;
    }
}
