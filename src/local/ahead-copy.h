#ifndef EMULATOR_SRC_LOCAL_AHEAD_COPY_H_
#define EMULATOR_SRC_LOCAL_AHEAD_COPY_H_
// The Vulkan side of an image filled over the card's copy engine for the graphics queue to read (KYTY_HIDDEN_AHEAD), apart from the
// emulator so that a test runs the same calls.
#include "ahead-untile.h"

#include <vulkan/vulkan_core.h>

namespace Ahead {

// Made for both queues' families (`families`, two, must outlive the call that makes it). An image made for one family alone, written
// on another's queue, has undefined contents for the first unless it is handed over, by a release there and an acquire on the
// graphics queue: that would be work for the graphics queue at the first use. The compression a card may give an image only one queue
// uses is not lost here: block-compressed ones get none (S400, an RX 9070 XT: sampled as fast, +0.00 % +- 0.06, the same memory).
inline void ForBothQueues(VkImageCreateInfo& info, const uint32_t* families) {
	info.sharingMode           = VK_SHARING_MODE_CONCURRENT;
	info.queueFamilyIndexCount = 2;
	info.pQueueFamilyIndices   = families;
}

// A new image's layout, the general one, which it keeps (an upload of the texture cache leaves its images in it too).
[[nodiscard]] inline VkImageMemoryBarrier FirstLayout(VkImage image) {
	VkImageMemoryBarrier barrier {VK_STRUCTURE_TYPE_IMAGE_MEMORY_BARRIER};
	barrier.dstAccessMask       = VK_ACCESS_TRANSFER_WRITE_BIT;
	barrier.oldLayout           = VK_IMAGE_LAYOUT_UNDEFINED;
	barrier.newLayout           = VK_IMAGE_LAYOUT_GENERAL;
	barrier.srcQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.dstQueueFamilyIndex = VK_QUEUE_FAMILY_IGNORED;
	barrier.image               = image;
	barrier.subresourceRange    = {VK_IMAGE_ASPECT_COLOR_BIT, 0, VK_REMAINING_MIP_LEVELS, 0, 1};
	return barrier;
}

// The copy of a rectangle of a level out of the staging memory, whose block's bytes begin at `staged` there.
[[nodiscard]] inline VkBufferImageCopy Region(const LevelCopy& copy, uint64_t staged) {
	VkBufferImageCopy region {};
	region.bufferOffset     = staged + copy.at;
	region.bufferRowLength  = copy.pitch * 4;
	region.imageSubresource = {VK_IMAGE_ASPECT_COLOR_BIT, copy.level, 0, 1};
	region.imageOffset      = {static_cast<int32_t>(copy.x), static_cast<int32_t>(copy.y), 0};
	region.imageExtent      = {copy.width, copy.height, 1};
	return region;
}

} // namespace Ahead

#endif // EMULATOR_SRC_LOCAL_AHEAD_COPY_H_
