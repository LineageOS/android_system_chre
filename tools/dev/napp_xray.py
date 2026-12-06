#!/usr/bin/env python3

#
# Copyright 2025, The Android Open Source Project
#
# Licensed under the Apache License, Version 2.0 (the "License");
# you may not use this file except in compliance with the License.
# You may obtain a copy of the License at
#
#     http://www.apache.org/licenses/LICENSE-2.0
#
# Unless required by applicable law or agreed to in writing, software
# distributed under the License is distributed on an "AS IS" BASIS,
# WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
# See the License for the specific language governing permissions and
# limitations under the License.
#

"""Displays the metadata of nanoapp .so or .napp files.

Usage: python3 napp_xray.py path_or_file
"""

import argparse
import ctypes
import os
from pathlib import Path
import re
import struct
import subprocess
import sys
import tempfile


# From system/chre/platform/shared/include/chre/platform/shared/nanoapp_support_lib_dso.h
class NanoappInfoFlags(ctypes.LittleEndianStructure):
  _fields_ = [
      ("isSystemNanoapp", ctypes.c_uint8, 1),
      ("isTcmNanoapp", ctypes.c_uint8, 1),
      ("reservedFlags", ctypes.c_uint8, 6),
  ]


# As interpreted in system/chre/chre_api/include/chre_api/chre/version.h
class NanoappVersion(ctypes.LittleEndianStructure):
  _fields_ = [
      ("patch", ctypes.c_uint16),
      ("minor", ctypes.c_uint8),
      ("major", ctypes.c_uint8),
  ]

  def __str__(self):
    return f"{self.major}.{self.minor}.{self.patch}"


# From system/chre/platform/shared/include/chre/platform/shared/nanoapp_support_lib_dso.h
class ChreNslNanoappInfo(ctypes.LittleEndianStructure):
  _fields_ = [
      ("magic", ctypes.c_uint32),
      ("structMinorVersion", ctypes.c_uint8),
      ("flags", NanoappInfoFlags),
      ("reserved", ctypes.c_uint8),
      ("targetApiVersion", ctypes.c_uint32),
      ("vendor", ctypes.c_uint32),
      ("name", ctypes.c_uint32),
      ("appId", ctypes.c_uint64),
      ("appVersion", NanoappVersion),
      # entryPoints struct starts
      ("start", ctypes.c_uint32),
      ("handleEvent", ctypes.c_uint32),
      ("end", ctypes.c_uint32),
      # entryPoints struct ends
      ("appVersionString", ctypes.c_uint32),
      ("appPermissions", ctypes.c_uint32),
      ("minChreApiVersion", ctypes.c_uint32),
      ("requestedThreadPriority", ctypes.c_int8),
  ]


# From system/chre/host/common/include/chre_host/napp_header.h
class NanoAppBinaryHeader(ctypes.LittleEndianStructure):
  _pack_ = 1
  _fields_ = [
      ("headerVersion", ctypes.c_uint32),
      ("magic", ctypes.c_uint32),
      ("appId", ctypes.c_uint64),
      ("appVersion", ctypes.c_uint32),
      ("flags", ctypes.c_uint32),
      ("hwHubType", ctypes.c_uint64),
      ("targetChreApiMajorVersion", ctypes.c_uint8),
      ("targetChreApiMinorVersion", ctypes.c_uint8),
      ("reserved", ctypes.c_uint8 * 6),
  ]


def _find_elf_offset(file_path: Path) -> int | None:
  """Searches for the ELF magic number and returns its offset."""
  elf_magic = b"\x7fELF"
  # Search within the first 64KB for the header, checking at 1KB intervals
  # as that's the usual alignment of the authentication header.
  search_limit = 65536
  step_size = 1024
  start_offset = 40 if file_path.name.endswith(".napp") else 0

  try:
    with open(file_path, "rb") as f:
      data = f.read(search_limit)
      for offset in range(start_offset, len(data), step_size):
        if data.startswith(elf_magic, offset):
          return offset
  except IOError:
    return None
  return None


class Elf32_Ehdr(ctypes.LittleEndianStructure):
  _pack_ = 1
  _fields_ = [
      ("e_ident", ctypes.c_uint8 * 16),
      ("e_type", ctypes.c_uint16),
      ("e_machine", ctypes.c_uint16),
      ("e_version", ctypes.c_uint32),
      ("e_entry", ctypes.c_uint32),
      ("e_phoff", ctypes.c_uint32),
      ("e_shoff", ctypes.c_uint32),
      ("e_flags", ctypes.c_uint32),
      ("e_ehsize", ctypes.c_uint16),
      ("e_phentsize", ctypes.c_uint16),
      ("e_phnum", ctypes.c_uint16),
      ("e_shentsize", ctypes.c_uint16),
      ("e_shnum", ctypes.c_uint16),
      ("e_shstrndx", ctypes.c_uint16),
  ]


class Elf32_Phdr(ctypes.LittleEndianStructure):
  _pack_ = 1
  _fields_ = [
      ("p_type", ctypes.c_uint32),
      ("p_offset", ctypes.c_uint32),
      ("p_vaddr", ctypes.c_uint32),
      ("p_paddr", ctypes.c_uint32),
      ("p_filesz", ctypes.c_uint32),
      ("p_memsz", ctypes.c_uint32),
      ("p_flags", ctypes.c_uint32),
      ("p_align", ctypes.c_uint32),
  ]


PT_NULL = 0
PT_LOAD = 1
PT_DYNAMIC = 2


class Elf32_Dyn(ctypes.LittleEndianStructure):
  _pack_ = 1
  _fields_ = [
      ("d_tag", ctypes.c_int32),
      ("d_val", ctypes.c_uint32),
  ]


class Elf32_Sym(ctypes.LittleEndianStructure):
  _pack_ = 1
  _fields_ = [
      ("st_name", ctypes.c_uint32),
      ("st_value", ctypes.c_uint32),
      ("st_size", ctypes.c_uint32),
      ("st_info", ctypes.c_uint8),
      ("st_other", ctypes.c_uint8),
      ("st_shndx", ctypes.c_uint16),
  ]


class Elf32_Rel(ctypes.LittleEndianStructure):
  _pack_ = 1
  _fields_ = [
      ("r_offset", ctypes.c_uint32),
      ("r_info", ctypes.c_uint32),
  ]


class Elf32_Rela(ctypes.LittleEndianStructure):
  _pack_ = 1
  _fields_ = [
      ("r_offset", ctypes.c_uint32),
      ("r_info", ctypes.c_uint32),
      ("r_addend", ctypes.c_int32),
  ]


DT_NULL = 0
DT_STRTAB = 5
DT_SYMTAB = 6
DT_RELA = 7
DT_RELASZ = 8
DT_RELAENT = 9
DT_STRSZ = 10
DT_SYMENT = 11
DT_REL = 17
DT_RELSZ = 18
DT_RELENT = 19


class ElfParser:

  def __init__(self, file_path, offset=0):
    self.f = open(file_path, "rb")
    self.offset = offset
    self.f.seek(offset)
    self.ehdr = Elf32_Ehdr()
    self.f.readinto(self.ehdr)

    self.phdrs = []
    self.f.seek(self.offset + self.ehdr.e_phoff)
    for _ in range(self.ehdr.e_phnum):
      phdr = Elf32_Phdr()
      self.f.readinto(phdr)
      self.phdrs.append(phdr)

  def close(self):
    self.f.close()

  def get_padded_mem_size(self):
    total = 0
    for phdr in self.phdrs:
      if phdr.p_type == PT_LOAD:
        memsize = phdr.p_memsz
        align = phdr.p_align
        if align > 0:
          quotient = (memsize + align - 1) // align
          total += align * quotient
        else:
          total += memsize
    return total if total > 0 else None

  def get_embedded_sig_len(self):
    for phdr in self.phdrs:
      if phdr.p_type == PT_NULL and phdr.p_offset > 0 and phdr.p_filesz > 0:
        return phdr.p_filesz
    return 0

  def get_elf_class_and_arch(self):
    elf_class = "ELF32" if self.ehdr.e_ident[4] == 1 else "ELF64"
    machine = self.ehdr.e_machine
    arch = (
        "ARM"
        if machine == 40
        else "RISC-V"
        if machine == 243
        else f"Unknown ({machine})"
    )
    # machine 164 is Hexagon
    if machine == 164:
      arch = "Hexagon"
    return elf_class, arch

  def get_file_offset_of_vaddr(self, vaddr):
    if vaddr == 0:
      return 0
    for phdr in self.phdrs:
      if phdr.p_type == PT_LOAD:
        if phdr.p_vaddr <= vaddr < phdr.p_vaddr + phdr.p_filesz:
          return phdr.p_offset + (vaddr - phdr.p_vaddr)
    return None

  def get_dynamic_tags(self):
    dyn_phdr = next((p for p in self.phdrs if p.p_type == PT_DYNAMIC), None)
    if not dyn_phdr:
      return {}

    dyn_offset = self.offset + dyn_phdr.p_offset
    self.f.seek(dyn_offset)
    tags = {}
    while True:
      dyn = Elf32_Dyn()
      if self.f.readinto(dyn) != ctypes.sizeof(Elf32_Dyn):
        break
      tags[dyn.d_tag] = dyn.d_val
      if dyn.d_tag == DT_NULL:
        break
    return tags

  def get_symbol(self, symbol_name):
    tags = self.get_dynamic_tags()
    if DT_SYMTAB not in tags or DT_STRTAB not in tags:
      return None

    sym_vaddr = tags[DT_SYMTAB]
    str_vaddr = tags[DT_STRTAB]
    sym_offset = self.get_file_offset_of_vaddr(sym_vaddr)
    str_offset = self.get_file_offset_of_vaddr(str_vaddr)

    if sym_offset is None or str_offset is None:
      return None

    sym_offset += self.offset
    str_offset += self.offset

    num_syms = (str_offset - sym_offset) // ctypes.sizeof(Elf32_Sym)
    if num_syms <= 0 or num_syms > 100000:
      num_syms = 10000

    self.f.seek(sym_offset)
    for _ in range(num_syms):
      sym = Elf32_Sym()
      if self.f.readinto(sym) != ctypes.sizeof(Elf32_Sym):
        break

      if sym.st_name > 0:
        cur_pos = self.f.tell()
        self.f.seek(str_offset + sym.st_name)
        name_bytes = []
        while True:
          b = self.f.read(1)
          if not b or b == b"\0":
            break
          name_bytes.append(b)
        name = b"".join(name_bytes).decode("utf-8", "ignore")
        self.f.seek(cur_pos)

        if name == symbol_name:
          return {"value": sym.st_value, "size": sym.st_size}
    return None

  def get_relocations(self):
    tags = self.get_dynamic_tags()
    relocations = []

    def parse_rels(vaddr, sz, ent, is_rela):
      offset = self.get_file_offset_of_vaddr(vaddr)
      if offset is None:
        return
      offset += self.offset
      self.f.seek(offset)
      num_entries = sz // ent
      for _ in range(num_entries):
        if is_rela:
          rel = Elf32_Rela()
          if self.f.readinto(rel) != ctypes.sizeof(Elf32_Rela):
            break
          rel_type = rel.r_info & 0xFF
          relocations.append(
              {"offset": rel.r_offset, "type": rel_type, "addend": rel.r_addend}
          )
        else:
          rel = Elf32_Rel()
          if self.f.readinto(rel) != ctypes.sizeof(Elf32_Rel):
            break
          rel_type = rel.r_info & 0xFF
          relocations.append(
              {"offset": rel.r_offset, "type": rel_type, "addend": 0}
          )

    if DT_REL in tags and DT_RELSZ in tags and DT_RELENT in tags:
      parse_rels(tags[DT_REL], tags[DT_RELSZ], tags[DT_RELENT], False)
    if DT_RELA in tags and DT_RELASZ in tags and DT_RELAENT in tags:
      parse_rels(tags[DT_RELA], tags[DT_RELASZ], tags[DT_RELAENT], True)

    return relocations

  def read_uint32_at_vaddr(self, vaddr):
    offset = self.get_file_offset_of_vaddr(vaddr)
    if offset is None:
      return None
    self.f.seek(offset + self.offset)
    data = self.f.read(4)
    if len(data) < 4:
      return None
    return struct.unpack("<I", data)[0]

  def read_string_at_vaddr(self, vaddr):
    offset = self.get_file_offset_of_vaddr(vaddr)
    if offset is None:
      return ""
    self.f.seek(offset + self.offset)
    byte_list = []
    while True:
      b = self.f.read(1)
      if not b or b == b"\0":
        break
      byte_list.append(b)
    return b"".join(byte_list).decode("utf-8", "ignore")

  def apply_relocation(
      self, vaddr, symbol_vaddr, field_offset, relocations, machine
  ):
    if not relocations:
      return vaddr
    target_vaddr = symbol_vaddr + field_offset
    for reloc in relocations:
      if reloc["offset"] == target_vaddr:
        if machine == "ARM" and reloc["type"] == 23:  # R_ARM_RELATIVE
          relocated = self.read_uint32_at_vaddr(reloc["offset"])
          return relocated if relocated is not None else vaddr
        elif machine == "RISC-V" and reloc["type"] == 3:  # R_RISCV_RELATIVE
          return reloc["addend"]
        elif machine == "Hexagon" and reloc["type"] == 35:  # R_HEX_RELATIVE
          return reloc["addend"]
    return vaddr


def get_chre_nanoapp_info(
    file_path: Path, elf_offset: int = 0
) -> tuple[dict | None, int | None, int]:
  try:
    ep = ElfParser(file_path, elf_offset)
  except IOError:
    return None, None, 0

  padded_size = ep.get_padded_mem_size()
  embedded_sig_len = ep.get_embedded_sig_len()

  symbol = ep.get_symbol("_chreNslDsoNanoappInfo")
  if not symbol:
    ep.close()
    return None, padded_size, embedded_sig_len

  elf_class, machine = ep.get_elf_class_and_arch()
  if elf_class != "ELF32":
    ep.close()
    return None, padded_size, embedded_sig_len

  relocations = ep.get_relocations()
  symbol_vaddr = symbol["value"]
  symbol_file_offset = ep.get_file_offset_of_vaddr(symbol_vaddr)

  if symbol_file_offset is None:
    ep.close()
    return None, padded_size, embedded_sig_len

  try:
    ep.f.seek(symbol_file_offset + ep.offset)
    nanoapp_info_struct_data = ep.f.read(symbol["size"])

    if len(nanoapp_info_struct_data) < 8:
      ep.close()
      return None, padded_size, embedded_sig_len

    info_struct = ChreNslNanoappInfo()
    copy_size = min(
        len(nanoapp_info_struct_data), ctypes.sizeof(ChreNslNanoappInfo)
    )
    ctypes.memmove(
        ctypes.addressof(info_struct),
        nanoapp_info_struct_data,
        copy_size,
    )

    vendor_vaddr = ep.apply_relocation(
        info_struct.vendor,
        symbol_vaddr,
        ChreNslNanoappInfo.vendor.offset,
        relocations,
        machine,
    )
    name_vaddr = ep.apply_relocation(
        info_struct.name,
        symbol_vaddr,
        ChreNslNanoappInfo.name.offset,
        relocations,
        machine,
    )
    app_version_string_vaddr = ep.apply_relocation(
        info_struct.appVersionString,
        symbol_vaddr,
        ChreNslNanoappInfo.appVersionString.offset,
        relocations,
        machine,
    )

    info = {
        "magic": info_struct.magic,
        "structMinorVersion": info_struct.structMinorVersion,
        "isSystemNanoapp": bool(info_struct.flags.isSystemNanoapp),
        "isTcmNanoapp": bool(info_struct.flags.isTcmNanoapp),
        "targetApiVersion": info_struct.targetApiVersion,
        "vendor": ep.read_string_at_vaddr(vendor_vaddr),
        "name": ep.read_string_at_vaddr(name_vaddr),
        "appId": info_struct.appId,
        "appVersion": info_struct.appVersion,
        "appVersionString": ep.read_string_at_vaddr(app_version_string_vaddr),
        "appPermissions": 0,
        "minChreApiVersion": 0,
        "requestedThreadPriority": 0,
    }

    if info["structMinorVersion"] >= 3:
      info["appPermissions"] = info_struct.appPermissions
    if info["structMinorVersion"] >= 4:
      info["minChreApiVersion"] = info_struct.minChreApiVersion
      info["requestedThreadPriority"] = info_struct.requestedThreadPriority

    ep.close()
    return info, padded_size, embedded_sig_len

  except (IOError, struct.error):
    ep.close()
    return None, padded_size, embedded_sig_len


def process_files(files_to_process: list[Path]):
  """Main function to find files, collect data, sort, and print results."""
  # --- Group Files ---
  grouped_files = {}
  for file_path in files_to_process:
    name = file_path.name
    if name.endswith(".napp"):
      grouped_files[name] = {"napp": file_path}
    elif name.endswith(".so"):
      base = name[:-3]
      grouped_files.setdefault(base, {})["so"] = file_path
    elif name.endswith(".napp_header"):
      base = name[:-12]
      grouped_files.setdefault(base, {})["napp_header"] = file_path

  # --- Data Collection ---
  file_data = []
  total_size = 0
  total_padded_size = 0

  for base_name, files in grouped_files.items():
    if "napp" in files:
      filename = files["napp"].name
    elif "so" in files and "napp_header" in files:
      filename = base_name
    elif "so" in files:
      filename = files["so"].name
    else:
      filename = files["napp_header"].name

    size = sum(f.stat().st_size for f in files.values())

    padded_size = None
    nanoapp_info = None
    header = None

    header_file = files.get("napp") or files.get("napp_header")
    if header_file:
      try:
        with open(header_file, "rb") as f:
          header_data = f.read(ctypes.sizeof(NanoAppBinaryHeader))
          if len(header_data) == ctypes.sizeof(NanoAppBinaryHeader):
            header = NanoAppBinaryHeader.from_buffer_copy(header_data)
      except IOError:
        pass

    is_signed = "No"
    elf_file = files.get("napp") or files.get("so")

    if elf_file:
      elf_offset = _find_elf_offset(elf_file)
      if elf_offset is not None:
        sig_len = (
            elf_offset - 40
            if elf_file.name.endswith(".napp") and elf_offset >= 40
            else elf_offset
        )

        nanoapp_info, padded_size, embedded_sig_len = get_chre_nanoapp_info(
            elf_file, elf_offset
        )

        if embedded_sig_len > 0:
          sig_len += embedded_sig_len

        if sig_len > 0:
          if sig_len % 1024 == 0:
            is_signed = f"Yes ({sig_len // 1024}k)"
          else:
            is_signed = f"Yes ({sig_len}B)"
        else:
          is_signed = "No"
    elif "napp_header" in files:
      header_size = files["napp_header"].stat().st_size
      if header_size > 40:
        sig_len = header_size - 40
        if sig_len % 1024 == 0:
          is_signed = f"Yes ({sig_len // 1024}k)"
        else:
          is_signed = f"Yes ({sig_len}B)"

    if padded_size is not None:
      total_padded_size += padded_size

    platform_id = " - "
    app_id = " - "
    app_version = " - "
    target_api_version = " - "

    if header:
      platform_id = f"0x{header.hwHubType:016x}"
      app_id = f"0x{header.appId:x}"
      v_patch = header.appVersion & 0xFFFF
      v_minor = (header.appVersion >> 16) & 0xFF
      v_major = (header.appVersion >> 24) & 0xFF
      app_version = f"{v_major}.{v_minor}.{v_patch}"
      target_api_version = (
          f"{header.targetChreApiMajorVersion}.{header.targetChreApiMinorVersion}"
      )

    if nanoapp_info:
      if nanoapp_info.get("appId") is not None:
        app_id = f"0x{nanoapp_info.get('appId'):x}"
      if nanoapp_info.get("appVersion") is not None:
        app_version = f"{nanoapp_info.get('appVersion')}"
      if nanoapp_info.get("targetApiVersion") is not None:
        target_api = nanoapp_info.get("targetApiVersion")
        api_major = (target_api >> 24) & 0xFF
        api_minor = (target_api >> 16) & 0xFF
        target_api_version = f"{api_major}.{api_minor}"

    file_data.append({
        "name": filename,
        "size": size,
        "padded": padded_size,
        "is_signed": is_signed,
        "nanoapp_name": (
            nanoapp_info.get("name", " - ") if nanoapp_info else " - "
        ),
        "nanoapp_vendor": (
            nanoapp_info.get("vendor", " - ") if nanoapp_info else " - "
        ),
        "nanoapp_app_id": app_id,
        "platform_id": platform_id,
        "nanoapp_app_version": app_version,
        "target_api_version": target_api_version,
        "nanoapp_is_system": (
            "Yes"
            if nanoapp_info and nanoapp_info.get("isSystemNanoapp")
            else ("No" if nanoapp_info else " - ")
        ),
        "nanoapp_is_tcm": (
            "Yes"
            if nanoapp_info and nanoapp_info.get("isTcmNanoapp")
            else ("No" if nanoapp_info else " - ")
        ),
    })
    total_size += size

  file_count = len(file_data)

  # --- Sort the collected data ---
  def sort_key(f):
    return f["name"]

  sorted_files = sorted(file_data, key=sort_key)

  # --- Pre-calculate column widths from sorted data for alignment ---
  has_header = any(f["platform_id"] != " - " for f in sorted_files)

  header1 = "Filename"
  header2 = "Size (bytes)"
  header3 = "Padded memsize (bytes)"
  header4 = "Signed"
  header5 = "Name"
  header6 = "Vendor"
  header7 = "App ID"
  header_platform_id = "Platform ID"
  header8 = "App Version"
  header9 = "Target API Version"
  header10 = "System"
  header11 = "TCM"
  total_label = f"Total ({file_count} files) :"

  # Convert all data to strings for width calculation
  col_data_str = []
  for f in sorted_files:
    col_data_str.append({
        "name": f["name"],
        "size": str(f["size"]),
        "pad": str(f["padded"]) if f["padded"] is not None else " - ",
        "is_signed": f["is_signed"],
        "nanoapp_name": f["nanoapp_name"],
        "nanoapp_vendor": f["nanoapp_vendor"],
        "nanoapp_app_id": f["nanoapp_app_id"],
        "platform_id": f["platform_id"],
        "nanoapp_app_version": f["nanoapp_app_version"],
        "target_api_version": f["target_api_version"],
        "nanoapp_is_system": f["nanoapp_is_system"],
        "nanoapp_is_tcm": f["nanoapp_is_tcm"],
    })

  # Find the max width for each column, including headers and total row
  max_name_len = max(
      [len(d["name"]) for d in col_data_str] + [len(header1), len(total_label)]
  )
  max_size_len = max(
      [len(d["size"]) for d in col_data_str]
      + [len(header2), len(str(total_size))]
  )
  max_pad_len = max(
      [len(d["pad"]) for d in col_data_str]
      + [len(header3), len(str(total_padded_size))]
  )
  max_is_signed_len = max(
      [len(d["is_signed"]) for d in col_data_str] + [len(header4)]
  )
  max_nanoapp_name_len = max(
      [len(d["nanoapp_name"]) for d in col_data_str] + [len(header5)]
  )
  max_nanoapp_vendor_len = max(
      [len(d["nanoapp_vendor"]) for d in col_data_str] + [len(header6)]
  )
  max_nanoapp_app_id_len = max(
      [len(d["nanoapp_app_id"]) for d in col_data_str] + [len(header7)]
  )
  max_platform_id_len = max(
      [len(d["platform_id"]) for d in col_data_str] + [len(header_platform_id)]
  )
  max_nanoapp_app_version_len = max(
      [len(d["nanoapp_app_version"]) for d in col_data_str] + [len(header8)]
  )
  max_target_api_version_len = max(
      [len(d["target_api_version"]) for d in col_data_str] + [len(header9)]
  )
  max_nanoapp_is_system_len = max(
      [len(d["nanoapp_is_system"]) for d in col_data_str] + [len(header10)]
  )
  max_nanoapp_is_tcm_len = max(
      [len(d["nanoapp_is_tcm"]) for d in col_data_str] + [len(header11)]
  )

  # Define column widths and formats
  columns_width = [
      max_name_len + 2,
      max(len(header2), max_size_len),
      max(len(header3), max_pad_len),
      max(len(header4), max_is_signed_len),
      max(len(header5), max_nanoapp_name_len),
      max(len(header6), max_nanoapp_vendor_len),
      max(len(header7), max_nanoapp_app_id_len),
  ]
  if has_header:
    columns_width.append(max(len(header_platform_id), max_platform_id_len))
  columns_width.extend([
      max(len(header8), max_nanoapp_app_version_len),
      max(len(header9), max_target_api_version_len),
      max(len(header10), max_nanoapp_is_system_len),
      max(len(header11), max_nanoapp_is_tcm_len),
  ])

  row_fmt = "  ".join(f"{{:>{width}}}" for width in columns_width)

  total_width = sum(columns_width) + 2 * (len(columns_width) - 1)

  separator = "-" * total_width

  # --- Print Headers ---
  headers = [
      header1,
      header2,
      header3,
      header4,
      header5,
      header6,
      header7,
  ]
  if has_header:
    headers.append(header_platform_id)
  headers.extend([
      header8,
      header9,
      header10,
      header11,
  ])
  print("\n" + row_fmt.format(*headers))
  print(separator)

  # --- Print Sorted Data ---
  for i, d_str in enumerate(col_data_str):
    row_data = [
        d_str["name"],
        d_str["size"],
        d_str["pad"],
        d_str["is_signed"],
        d_str["nanoapp_name"],
        d_str["nanoapp_vendor"],
        d_str["nanoapp_app_id"],
    ]
    if has_header:
      row_data.append(d_str["platform_id"])
    row_data.extend([
        d_str["nanoapp_app_version"],
        d_str["target_api_version"],
        d_str["nanoapp_is_system"],
        d_str["nanoapp_is_tcm"],
    ])
    print(row_fmt.format(*row_data))

  # --- Print Totals ---
  if file_count > 1:
    print(separator)
    total_row = [
        total_label,
        total_size,
        total_padded_size if total_padded_size > 0 else " - ",
        "",  # Empty for is_signed total
        "",  # Empty for nanoapp name total
        "",  # Empty for nanoapp vendor total
        "",  # Empty for nanoapp app ID total
    ]
    if has_header:
      total_row.append("")  # Empty for platform ID total
    total_row.extend([
        "",  # Empty for nanoapp app version total
        "",  # Empty for target api version total
        "",  # Empty for nanoapp is_system total
        "",  # Empty for nanoapp is_tcm total
    ])
    print(row_fmt.format(*total_row))
  print()


def main():
  """Parses command-line arguments and runs the processing function."""
  parser = argparse.ArgumentParser(
      description=(
          "Extract size and general nanoapp info for CHRE nanoapp .so, .napp,"
          " or .napp_header files."
      ),
      epilog=(
          "This script analyzes CHRE nanoapp ELF files to provide size and"
          " metadata."
      ),
  )
  parser.add_argument(
      "path_or_file", help="The directory or file name to analyze."
  )
  args = parser.parse_args()

  input_path = Path(args.path_or_file)
  if not input_path.exists():
    print(f"Error: Path/File does not exist: {input_path}", file=sys.stderr)
    sys.exit(1)

  files_to_process = []
  if input_path.is_dir():
    for pattern in ("*.so", "*.napp", "*.napp_header"):
      files_to_process.extend(sorted(list(input_path.glob(pattern))))
  elif input_path.is_file():
    if (
        input_path.name.endswith(".so")
        or input_path.name.endswith(".napp")
        or input_path.name.endswith(".napp_header")
    ):
      files_to_process.append(input_path)

  if not files_to_process:
    print(
        "Error: No valid .so, .napp, or .napp_header file(s) found. Input"
        f" path/file: `{input_path}`",
        file=sys.stderr,
    )
    sys.exit(1)

  process_files(files_to_process)


if __name__ == "__main__":
  main()
