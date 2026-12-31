//! GPU memory suballocation.
//!
//! The wgpu backend tunes its allocator to 4–16 MiB manual blocks because the
//! default policy pins a whole block behind one live buffer. This allocator makes
//! that policy explicit and owned: blocks are per memory type, sized between
//! [`MIN_BLOCK_BYTES`] and [`MAX_BLOCK_BYTES`] (a larger single allocation gets a
//! dedicated block), and ranges are first-fit with alignment; frees coalesce.
//!
//! The range logic is a pure free-list so it is tested without a GPU. All Vulkan
//! calls sit in [`Allocator`], which the renderer owns on the submission thread:
//! allocation is `&mut`, so there are no locks or atomics in the path. Freeing an
//! allocation requires the GPU work using it to be complete — the frame module's
//! fence discipline provides that ordering; this type does not wait.

use crate::error::{Error, Result};
use ash::vk;

/// Smallest block created for a suballocated range.
const MIN_BLOCK_BYTES: u64 = 4 << 20;
/// Largest block created for suballocation; bigger requests own their block.
const MAX_BLOCK_BYTES: u64 = 256 << 20;

/// One suballocated range inside a block.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
struct FreeRange {
    offset: u64,
    size: u64,
}

/// Sorted, coalesced free ranges of one block. Pure logic, no Vulkan calls.
#[derive(Clone, Debug, PartialEq, Eq)]
pub struct FreeList {
    ranges: Vec<FreeRange>,
}

impl FreeList {
    /// A free list covering `[0, total)`.
    #[must_use]
    pub fn new(total: u64) -> Self {
        Self {
            ranges: if total > 0 {
                vec![FreeRange {
                    offset: 0,
                    size: total,
                }]
            } else {
                Vec::new()
            },
        }
    }

    /// Total bytes currently free.
    #[must_use]
    pub fn total_free(&self) -> u64 {
        self.ranges.iter().map(|range| range.size).sum()
    }

    /// Finds the first range where `size` fits at `align` alignment and carves it
    /// out, returning the aligned offset. Alignment padding stays free.
    pub fn allocate(&mut self, size: u64, align: u64) -> Option<u64> {
        if size == 0 {
            return None;
        }
        let align = align.max(1);
        for index in 0..self.ranges.len() {
            let range = self.ranges[index];
            let aligned = align_up(range.offset, align)?;
            let end = aligned.checked_add(size)?;
            let range_end = range.offset.checked_add(range.size)?;
            if end > range_end {
                continue;
            }
            let mut replacement = Vec::with_capacity(2);
            if aligned > range.offset {
                replacement.push(FreeRange {
                    offset: range.offset,
                    size: aligned - range.offset,
                });
            }
            if end < range_end {
                replacement.push(FreeRange {
                    offset: end,
                    size: range_end - end,
                });
            }
            self.ranges.splice(index..index + 1, replacement);
            return Some(aligned);
        }
        None
    }

    /// Returns a range, coalescing with immediately adjacent neighbours.
    pub fn free(&mut self, offset: u64, size: u64) {
        if size == 0 {
            return;
        }
        let mut range = FreeRange { offset, size };
        let mut insert_at = self
            .ranges
            .iter()
            .position(|existing| existing.offset > offset)
            .unwrap_or(self.ranges.len());
        if insert_at > 0 {
            let previous = self.ranges[insert_at - 1];
            if previous.offset + previous.size >= range.offset {
                let end = (previous.offset + previous.size).max(range.offset + range.size);
                range.offset = previous.offset.min(range.offset);
                range.size = end - range.offset;
                self.ranges.remove(insert_at - 1);
                insert_at -= 1;
            }
        }
        if insert_at < self.ranges.len() {
            let next = self.ranges[insert_at];
            if range.offset + range.size >= next.offset {
                let end = (range.offset + range.size).max(next.offset + next.size);
                range.size = end - range.offset;
                self.ranges.remove(insert_at);
            }
        }
        self.ranges.insert(insert_at, range);
    }
}

/// Aligns `value` up to `align`, which callers pass as a power of two.
fn align_up(value: u64, align: u64) -> Option<u64> {
    debug_assert!(align.is_power_of_two());
    value.checked_add(align - 1).map(|v| v & !(align - 1))
}

/// Where one allocation lives inside its block.
#[derive(Clone, Copy, Debug, PartialEq, Eq)]
pub struct Allocation {
    /// Index of the memory type inside the device's memory properties.
    pub memory_type: u32,
    /// Index of the block inside the allocator.
    pub block: usize,
    /// Byte offset of the allocation inside the block's device memory.
    pub offset: u64,
    /// Size of the allocation in bytes.
    pub size: u64,
}

/// Snapshot of allocator use, for benchmarking and budget decisions.
#[derive(Clone, Copy, Debug, Default, PartialEq, Eq)]
pub struct AllocatorStats {
    /// Live blocks (device-memory allocations).
    pub blocks: usize,
    /// Bytes handed out and not yet freed.
    pub live_bytes: u64,
    /// Bytes inside live blocks that are currently free.
    pub free_bytes: u64,
    /// Number of live allocations.
    pub live_allocations: usize,
}

/// One Vulkan device-memory block and its free ranges.
struct Block {
    memory: vk::DeviceMemory,
    memory_type: u32,
    free_list: FreeList,
}

/// Suballocates device memory for buffers and images on one logical device.
pub struct Allocator {
    device: ash::Device,
    /// `(property flags, heap index)` per memory type, in device order.
    memory_types: Vec<(vk::MemoryPropertyFlags, u32)>,
    blocks: Vec<Block>,
    live_bytes: u64,
    live_allocations: usize,
}

impl Allocator {
    /// Creates an allocator for `device` using the given memory-type table
    /// (extracted from the physical device's memory properties).
    #[must_use]
    pub fn new(device: ash::Device, memory_types: &[(vk::MemoryPropertyFlags, u32)]) -> Self {
        Self {
            device,
            memory_types: memory_types.to_vec(),
            blocks: Vec::new(),
            live_bytes: 0,
            live_allocations: 0,
        }
    }

    /// The number of memory types in the table.
    #[must_use]
    pub fn memory_type_count(&self) -> u32 {
        self.memory_types.len() as u32
    }

    /// Whether the allocation's memory type is CPU-visible (mappable).
    #[must_use]
    pub fn is_host_visible(&self, allocation: Allocation) -> bool {
        self.memory_types
            .get(allocation.memory_type as usize)
            .is_some_and(|(flags, _)| flags.contains(vk::MemoryPropertyFlags::HOST_VISIBLE))
    }

    /// Finds a memory type allowed by `type_bits` whose properties cover
    /// `required`, preferring types that also cover `preferred`.
    #[must_use]
    pub fn find_memory_type(
        &self,
        type_bits: u32,
        required: vk::MemoryPropertyFlags,
        preferred: vk::MemoryPropertyFlags,
    ) -> Option<u32> {
        for wanted in [required | preferred, required] {
            for (index, (flags, _)) in self.memory_types.iter().enumerate() {
                let allowed = type_bits & (1 << index) != 0;
                if allowed && flags.contains(wanted) {
                    return Some(index as u32);
                }
            }
        }
        None
    }

    /// Allocates `size` bytes at `alignment` in a memory type allowed by
    /// `type_bits`, reusing free ranges before growing with a new block.
    pub fn allocate(
        &mut self,
        size: u64,
        alignment: u64,
        type_bits: u32,
        required: vk::MemoryPropertyFlags,
        preferred: vk::MemoryPropertyFlags,
    ) -> Result<Allocation> {
        if size == 0 {
            return Err(Error::ZeroAllocation);
        }
        let alignment = alignment.max(1);
        let memory_type = self
            .find_memory_type(type_bits, required, preferred)
            .ok_or(Error::MemoryTypeNotFound)?;
        for (index, block) in self.blocks.iter_mut().enumerate() {
            if block.memory_type != memory_type {
                continue;
            }
            if let Some(offset) = block.free_list.allocate(size, alignment) {
                self.live_bytes += size;
                self.live_allocations += 1;
                return Ok(Allocation {
                    memory_type,
                    block: index,
                    offset,
                    size,
                });
            }
        }
        let block_size = block_size_for(size, alignment);
        let create_info = vk::MemoryAllocateInfo {
            allocation_size: block_size,
            memory_type_index: memory_type,
            ..Default::default()
        };
        // SAFETY: `block_size` and `memory_type` come from the device's own
        // requirements and memory-type table, both valid for this device.
        let memory = unsafe { self.device.allocate_memory(&create_info, None) }
            .map_err(|result| Error::vulkan("allocate_memory", result))?;
        let mut free_list = FreeList::new(block_size);
        let offset = free_list
            .allocate(size, alignment)
            .expect("a fresh block fits the request it was sized for");
        self.blocks.push(Block {
            memory,
            memory_type,
            free_list,
        });
        self.live_bytes += size;
        self.live_allocations += 1;
        Ok(Allocation {
            memory_type,
            block: self.blocks.len() - 1,
            offset,
            size,
        })
    }

    /// Returns an allocation to its block's free list. The caller must guarantee
    /// the GPU is finished with the memory (see the module docs).
    pub fn free(&mut self, allocation: Allocation) {
        let Some(block) = self.blocks.get_mut(allocation.block) else {
            debug_assert!(false, "freeing an allocation from a dead block");
            return;
        };
        debug_assert_eq!(block.memory_type, allocation.memory_type);
        block.free_list.free(allocation.offset, allocation.size);
        self.live_bytes = self.live_bytes.saturating_sub(allocation.size);
        self.live_allocations = self.live_allocations.saturating_sub(1);
    }

    /// The device memory and offset an allocation binds at.
    #[must_use]
    pub fn bind_target(&self, allocation: Allocation) -> Option<(vk::DeviceMemory, u64)> {
        let block = self.blocks.get(allocation.block)?;
        (block.memory_type == allocation.memory_type).then_some((block.memory, allocation.offset))
    }

    /// Current use snapshot.
    #[must_use]
    pub fn stats(&self) -> AllocatorStats {
        AllocatorStats {
            blocks: self.blocks.len(),
            live_bytes: self.live_bytes,
            free_bytes: self.blocks.iter().map(|b| b.free_list.total_free()).sum(),
            live_allocations: self.live_allocations,
        }
    }

    /// Frees every block's device memory. The renderer calls this while the
    /// logical device is still alive, after waiting for the GPU to go idle.
    pub fn destroy(&mut self) {
        for block in self.blocks.drain(..) {
            // SAFETY: The renderer waited for device idle and destroys blocks
            // exactly once (drained here), while the device is alive.
            unsafe { self.device.free_memory(block.memory, None) };
        }
        self.live_bytes = 0;
        self.live_allocations = 0;
    }
}

impl Drop for Allocator {
    fn drop(&mut self) {
        self.destroy();
    }
}

/// Block size for one request: the request itself aligned, clamped into the
/// suballocation range, never smaller than the request.
fn block_size_for(size: u64, alignment: u64) -> u64 {
    let aligned = align_up(size, alignment.max(1)).unwrap_or(size);
    if aligned <= MAX_BLOCK_BYTES {
        aligned.max(MIN_BLOCK_BYTES)
    } else {
        aligned
    }
}

#[cfg(test)]
mod tests {
    use super::*;

    #[test]
    fn carves_sequential_ranges() {
        let mut list = FreeList::new(1024);
        assert_eq!(list.allocate(256, 1), Some(0));
        assert_eq!(list.allocate(256, 1), Some(256));
        assert_eq!(list.allocate(512, 1), Some(512));
        assert_eq!(list.allocate(1, 1), None);
        assert_eq!(list.total_free(), 0);
    }

    #[test]
    fn alignment_padding_stays_free() {
        let mut list = FreeList::new(1024);
        assert_eq!(list.allocate(24, 8), Some(0));
        // Next free byte is 24; a 16-byte-aligned allocation lands at 32.
        assert_eq!(list.allocate(16, 16), Some(32));
        assert_eq!(list.total_free(), 1024 - 24 - 16);
        // The 8 padding bytes before the aligned allocation remain usable.
        assert_eq!(list.allocate(8, 8), Some(24));
    }

    #[test]
    fn freed_ranges_reuse_and_coalesce() {
        let mut list = FreeList::new(1024);
        let a = list.allocate(256, 1).unwrap();
        let b = list.allocate(256, 1).unwrap();
        let c = list.allocate(256, 1).unwrap();
        list.free(a, 256);
        list.free(c, 256);
        // The hole at `a` fits 128; the coalesced tail does not merge with it.
        assert_eq!(list.allocate(128, 1), Some(a));
        list.free(b, 256);
        // a's first 128 bytes are allocated again, so the free space coalesces into
        // one range of 896 bytes starting at a+128.
        assert_eq!(list.total_free(), 896);
        assert_eq!(list.allocate(896, 1), Some(a + 128));
    }

    #[test]
    fn free_merges_both_neighbours() {
        let mut list = FreeList::new(512);
        let a = list.allocate(128, 1).unwrap();
        let b = list.allocate(128, 1).unwrap();
        let c = list.allocate(128, 1).unwrap();
        list.free(a, 128);
        list.free(c, 128);
        list.free(b, 128);
        assert_eq!(list.total_free(), 512);
        assert_eq!(list.allocate(512, 1), Some(0));
    }

    #[test]
    fn oversized_and_zero_requests_fail() {
        let mut list = FreeList::new(64);
        assert_eq!(list.allocate(65, 1), None);
        assert_eq!(list.allocate(0, 1), None);
    }

    #[test]
    fn block_sizes_clamp_to_the_suballocation_range() {
        assert_eq!(block_size_for(1, 1), MIN_BLOCK_BYTES);
        assert_eq!(block_size_for(8 << 20, 1), 8 << 20);
        assert_eq!(block_size_for(1 << 30, 1), 1 << 30);
        // Alignment can push a request past the cap; the block must still fit it.
        assert_eq!(block_size_for(MAX_BLOCK_BYTES - 8, 256), MAX_BLOCK_BYTES);
    }
}
