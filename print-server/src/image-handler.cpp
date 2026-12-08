#include "common.h"
#include "logger.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_FAILURE_USERMSG
#include "stb_image.h"

/* Checks if the image dimensions are valid.
 * @param image_data Pointer to the image data in memory.
 * @param len Length of the image data in bytes.
 * @param is_valid Boolean indicating if the image is valid.
 * @return True if image parsing is successful, false otherwise.
 */
bool checkImageDimensions(const char* image_data, int len, bool* is_valid) {
  int width, height, comp;

  if (stbi_info_from_memory(reinterpret_cast<const unsigned char*>(image_data),
                            len, &width, &height, &comp) != 1) {
    logger::warn(std::string("Failed to parse image from memory: ") +
                 stbi_failure_reason());
    return false;
  }
  *is_valid =
      (width == expected_image_width) && (height == expected_image_height);
  return true;
}
