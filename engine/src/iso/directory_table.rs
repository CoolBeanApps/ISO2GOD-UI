use byteorder::{LE, ReadBytesExt};

use std::io::{Read, Seek, SeekFrom};
use std::collections::HashSet;

use bitflags::bitflags;

use anyhow::{Context, Error, ensure};

use super::*;

pub struct DirectoryTable {
    pub sector: u32,
    pub size: u32,
    pub entries: Vec<DirectoryEntry>,
}

pub struct DirectoryEntry {
    pub attributes: DirectoryEntryAttributes,
    pub name: String,
    pub name_length: u8,
    pub sector: u32,
    pub size: u32,
    pub subtree_left: u16,
    pub subtree_right: u16,
    pub subdirectory: Option<DirectoryTable>,
}

bitflags! {
    #[derive(Clone, Copy, Debug, PartialEq, Eq)]
    pub struct DirectoryEntryAttributes: u8 {
        const ARCHIVE = 0x20;
        const DIRECTORY = 0x10;
        const HIDDEN = 0x02;
        const NORMAL = 0x80;
        const READ_ONLY = 0x01;
        const SYSTEM = 0x04;
    }
}

struct ReadState {
    active_directories: HashSet<(u32, u32)>,
    remaining_entries: usize,
}

impl DirectoryTable {
    pub fn read_root<R: Read + Seek>(
        mut reader: R,
        volume: &VolumeDescriptor,
    ) -> Result<DirectoryTable, Error> {
        Self::read(
            &mut reader,
            volume,
            volume.root_directory_sector,
            volume.root_directory_size,
            &mut ReadState {
                active_directories: HashSet::new(),
                remaining_entries: 262_144,
            },
            "/",
        )
    }

    fn read<R: Read + Seek>(
        reader: &mut R,
        volume: &VolumeDescriptor,
        sector: u32,
        size: u32,
        state: &mut ReadState,
        path: &str,
    ) -> Result<DirectoryTable, Error> {
        if size == 0 {
            return Ok(DirectoryTable { sector, size, entries: Vec::new() });
        }
        let relative_start = u64::from(sector) * volume.sector_size;
        ensure!(relative_start + u64::from(size) <= volume.volume_size,
            "directory {path:?} extends beyond the ISO: sector {sector}, size {size} bytes, game partition {} bytes",
            volume.volume_size);
        ensure!(state.active_directories.len() < 128, "directory nesting exceeds 128 levels at {path:?}");
        ensure!(state.active_directories.insert((sector, size)), "directory cycle at {path:?} (sector {sector})");
        let result = Self::read_tree(reader, volume, sector, size, state, path)
            .with_context(|| format!("reading directory {path:?} (sector {sector}, {size} bytes)"));
        state.active_directories.remove(&(sector, size));
        result
    }

    fn read_tree<R: Read + Seek>(
        reader: &mut R, volume: &VolumeDescriptor, sector: u32, size: u32,
        state: &mut ReadState, path: &str,
    ) -> Result<DirectoryTable, Error> {
        let mut entries = Vec::<DirectoryEntry>::new();
        let table_start = volume.root_offset + u64::from(sector) * volume.sector_size;
        let mut pending = vec![0_u32];
        let mut visited = HashSet::new();

        // XDVDFS entries form a binary tree. Only child pointers identify entries;
        // unused space between nodes may contain arbitrary bytes, not terminators.
        while let Some(offset) = pending.pop() {
            ensure!(visited.insert(offset), "repeated or cyclic directory entry at byte {offset}");
            ensure!(state.remaining_entries > 0, "ISO directory tree exceeds 262144 entries");
            state.remaining_entries -= 1;
            let entry = DirectoryEntry::read_at(reader, volume, table_start, size, offset)?;
            if let Some(entry) = entry {
                for child in [entry.subtree_right, entry.subtree_left] {
                    if child != 0 { pending.push(u32::from(child) * 4); }
                }
                entries.push(entry);
            } else {
                ensure!(offset == 0, "directory child points to unused data at byte {offset}");
            }
        }

        for entry in &mut entries {
            if entry.is_directory() {
                let child_path = format!("{}/{}", path.trim_end_matches('/'), entry.name);
                entry.subdirectory = Some(Self::read(reader, volume, entry.sector,
                    entry.size, state, &child_path)?);
            }
        }
        Ok(DirectoryTable { sector, size, entries })
    }

    pub fn get_entry(&self, name: &str) -> Option<&DirectoryEntry> {
        self.entries
            .iter()
            .find(|e| e.name.eq_ignore_ascii_case(name))
    }
}

impl DirectoryEntry {
    fn read_at<R: Read + Seek>(
        reader: &mut R,
        volume: &VolumeDescriptor,
        table_start: u64,
        table_size: u32,
        offset: u32,
    ) -> Result<Option<DirectoryEntry>, Error> {
        ensure!(u64::from(offset) + 4 <= u64::from(table_size),
            "directory entry pointer {offset} is outside its {table_size}-byte table");
        reader.seek(SeekFrom::Start(table_start + u64::from(offset)))?;
        let subtree_left = reader.read_u16::<LE>()?;
        let subtree_right = reader.read_u16::<LE>()?;

        if subtree_left == 0xffff || subtree_right == 0xffff {
            return Ok(None);
        }

        ensure!(u64::from(offset) + 14 <= u64::from(table_size),
            "directory entry header at byte {offset} exceeds its table");
        let sector = reader.read_u32::<LE>()?;
        let size = reader.read_u32::<LE>()?;
        let attributes = DirectoryEntryAttributes::from_bits_truncate(reader.read_u8()?);
        let name_length = reader.read_u8()?;

        if name_length == 0 {
            ensure!(subtree_left == 0 && subtree_right == 0 && sector == 0 && size == 0,
                "directory entry at byte {offset} has no filename");
            return Ok(None);
        }
        ensure!(u64::from(offset) + 14 + u64::from(name_length) <= u64::from(table_size),
            "filename at byte {offset} exceeds its directory table");

        let mut name = vec![0_u8; name_length as usize];
        reader.read_exact(&mut name)?;
        let name = String::from_utf8_lossy(&name).into_owned();

        if size > 0 {
            ensure!(u64::from(sector) * volume.sector_size + u64::from(size) <= volume.volume_size,
                "entry {name:?} extends beyond the ISO: sector {sector}, size {size} bytes, game partition {} bytes",
                volume.volume_size);
        }

        Ok(Some(DirectoryEntry {
            subtree_left,
            subtree_right,
            sector,
            size,
            attributes,
            name_length,
            name,
            subdirectory: None,
        }))
    }

    pub fn is_directory(&self) -> bool {
        self.attributes
            .contains(DirectoryEntryAttributes::DIRECTORY)
    }
}
