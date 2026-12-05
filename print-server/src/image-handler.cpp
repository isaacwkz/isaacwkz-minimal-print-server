#include <iostream>

#include "common.h"

#define STB_IMAGE_STATIC
#define STB_IMAGE_IMPLEMENTATION
#define STBI_ONLY_PNG
#define STBI_FAILURE_USERMSG
#include "stb_image.h"

/* Checks if the image demensions are valid.
 * @param image_data Pointer to the image data in memory.
 * @param len Length of the image data in bytes.
 * @param is_valid Boolean indicating if the image is valid.
 * @return True if image parsing is successful, false otherwise.
 */
bool check_image_dimensions(const char* image_data, int len, bool* is_valid) {
  int width, height, comp;
  int ret;

  if (stbi_info_from_memory(reinterpret_cast<const unsigned char*>(image_data),
                            len, &width, &height, &comp) != 1) {
    std::cout << "Failed to parse image from memory. Error: "
              << stbi_failure_reason() << std::endl;
    return false;
  }
  *is_valid =
      (width == expected_image_width) && (height == expected_image_height);
  return true;
}