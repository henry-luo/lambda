#!/usr/bin/env python3
"""
Premake5 Generator for Lambda Build System
Migrates from shell-based compile.sh to Premake5-based build system
while preserving the existing JSON configuration structure.
"""

import json
import os
import sys
import glob
import fnmatch
import shlex
import platform
import copy
import hashlib
import shutil
import subprocess
from datetime import datetime
from pathlib import Path
from typing import Dict, List, Any, Optional
from split_paths import (ensure_split_include_dirs, optional_library_available, resolve_split_paths,
                         sibling_roots, thorvg_openmp_archives, use_input_scripts)
use_input_scripts()
from build_config import load_build_config, resolve_source_sets

# Verbosity: progress/DEBUG output is silenced by default so build invocations
# stay quiet; pass --verbose (-V) to restore it. Real errors and warnings always
# go to stderr via elog() regardless, so silencing stdout never hides failures.
_VERBOSE = False

def vlog(*args, **kwargs):
    """Progress/DEBUG output — shown only when --verbose is set."""
    if _VERBOSE:
        print(*args, **kwargs)

def elog(*args, **kwargs):
    """Error/warning output — always shown, on stderr."""
    kwargs.setdefault('file', sys.stderr)
    print(*args, **kwargs)

# The reviewed set of host symbols Jube modules may resolve (D9.4.6).
HOST_EXPORT_LIST = Path(__file__).resolve().parent.parent / 'lambda' / 'jube' / 'jube_host_exports.txt'

def read_host_export_list(path: Path = HOST_EXPORT_LIST) -> List[str]:
    """Linker names in the allowlist: one per line, '#' starts a comment."""
    names = []
    with open(path, 'r', encoding='utf-8') as f:
        for line in f:
            name = line.split('#', 1)[0].strip()
            if name:
                names.append(name)
    return names

def glob_premake_paths(pattern: str) -> List[str]:
    """Return glob matches with Lua-safe, platform-neutral separators."""
    return [Path(match).as_posix() for match in glob.glob(pattern, recursive=False)]

class PremakeGenerator:
    def __init__(self, config_path: str = "build_lambda_config.json", explicit_platform: str = None, variant: str = None,
                 linux_multiarch_triplet: Optional[str] = None,
                 linux_pkg_config_includes: Optional[List[str]] = None,
                 target_architecture: Optional[str] = None, config_data: Optional[Dict[str, Any]] = None):
        """Linux toolchain facts default to probing the host gcc/pkg-config;
        passing them in lets a non-Linux host generate the Linux config for validation."""
        raw_config = copy.deepcopy(config_data) if config_data is not None else load_build_config(config_path)
        self.config = resolve_split_paths(raw_config)
        # Generated contracts must exist before any project consumes their headers.
        for generator in self.config.get('code_generators', []):
            script = generator['script'].replace('${input_root}', str(sibling_roots()[0]))
            subprocess.run([sys.executable, script, *generator.get('args', [])], check=True)
        configurable_defines = self.config.get('configurable_defines', {})
        if configurable_defines:
            resolved_defines = self.config.setdefault('defines', [])
            for name, default_value in configurable_defines.items():
                if not name or not name.replace('_', '').isalnum() or name[0].isdigit():
                    raise ValueError(f"Invalid configurable define name: {name!r}")
                value = os.environ.get(name, str(default_value))
                resolved_defines.append(f"{name}={value}")
        self.premake_content = []
        self._linux_pkg_config_includes: Optional[List[str]] = linux_pkg_config_includes
        self.variant = variant
        self.variant_config = {}
        # (makefile-relative path, text) of the host export list; see _host_export_link_options
        self.host_export_file = None
        self.coverage_bin_dir = os.environ.get('LAMBDA_COVERAGE_BIN_DIR', 'test/coverage/bin')

        # Add platform detection for use throughout the generator
        import platform
        current_platform = platform.system()

        # If explicit platform is provided, use it to override platform detection
        if explicit_platform:
            if explicit_platform in ['mac', 'macos', 'darwin']:
                self.use_linux_config = False
                self.use_macos_config = True
                self.use_windows_config = False
            elif explicit_platform in ['linux', 'lin']:
                self.use_linux_config = True
                self.use_macos_config = False
                self.use_windows_config = False
            elif explicit_platform in ['windows', 'win']:
                self.use_linux_config = False
                self.use_macos_config = False
                self.use_windows_config = True
            else:
                raise ValueError(f"Unknown platform '{explicit_platform}'. Use 'mac', 'linux', or 'windows'")
        else:
            # Use auto-detection
            self.use_linux_config = (current_platform == 'Linux' or
                                     self.config.get('platform') == 'Linux_x64' or
                                     self.config.get('platform') == 'Linux')
            self.use_macos_config = (current_platform == 'Darwin' or
                                    self.config.get('platform') == 'macOS' or
                                    self.config.get('platform') == 'Darwin')
            self.use_windows_config = (current_platform == 'Windows' or
                                      current_platform.startswith('MINGW') or
                                      current_platform.startswith('MSYS') or
                                      current_platform.startswith('CYGWIN') or
                                      'MSYS_NT' in current_platform or
                                      'MINGW' in current_platform or
                                      self.config.get('platform') == 'Windows')

        architecture = (target_architecture or platform.machine()).lower()
        self.target_architecture = {
            'aarch64': 'arm64', 'amd64': 'x86_64', 'x64': 'x86_64'
        }.get(architecture, architecture)
        self._resolve_source_sets()

        if self.use_macos_config:
            self._prepare_macos_archive_without_members()

        # Apply variant overlay (e.g., 'cli' for headless build) before parsing libraries
        if self.variant:
            self._apply_variant_overlay(self.variant)
            # A profile may replace the include list, so retain sibling roots.
            ensure_split_include_dirs(self.config)

        self._expand_node_module_targets()
        self._expand_validation_source_targets()

        self.linux_multiarch_triplet = None
        self.linux_multiarch_libdir = None
        if self.use_linux_config:
            self._resolve_linux_multiarch_paths(linux_multiarch_triplet)
        self.external_libraries = self._parse_external_libraries()

    def _resolve_source_sets(self) -> None:
        """Resolve JSON-owned source/flag groups for the selected native target."""
        system = ('windows' if self.use_windows_config else
                  'linux' if self.use_linux_config else 'macos')
        for target in self.config.get('targets', []):
            resolve_source_sets(target, system, self.target_architecture)

    def _resolve_linux_multiarch_paths(self, triplet: Optional[str] = None) -> None:
        """Resolve Debian archive paths for the given triplet, else the native compiler target."""
        if triplet is None:
            result = subprocess.run(
                ['gcc', '-print-multiarch'], capture_output=True, text=True,
            )
            triplet = result.stdout.strip()
            if result.returncode != 0 or not triplet:
                raise RuntimeError('could not determine Linux multiarch triplet from gcc')
        self.linux_multiarch_triplet = triplet
        self.linux_multiarch_libdir = f'/usr/lib/{triplet}'
        for key in ('libraries', 'dev_libraries'):
            for library in self.config.get('platforms', {}).get('linux', {}).get(key, []):
                lib_path = library.get('lib', '')
                if '${multiarch}' in lib_path:
                    library['lib'] = lib_path.replace('${multiarch}', triplet)

    def _prepare_macos_archive_without_members(self) -> None:
        """Materialize macOS static archives without private bundled providers."""
        for library in self.config.get('libraries', []):
            excluded_members = library.get('exclude_archive_members', [])
            source_library = library.get('source_lib')
            output_library = library.get('lib')
            if not excluded_members or not source_library or not output_library:
                continue
            source_path = Path(source_library)
            output_path = Path(output_library)
            if not source_path.is_file():
                raise RuntimeError(f"missing source archive: {source_path}")
            archive_members = []
            if output_path.is_file():
                listed = subprocess.run(['ar', '-t', str(output_path)],
                                        stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                        text=True, check=False)
                if listed.returncode == 0:
                    archive_members = listed.stdout.splitlines()
            needs_refresh = (not output_path.is_file() or
                             source_path.stat().st_mtime_ns > output_path.stat().st_mtime_ns or
                             any(member in archive_members for member in excluded_members))
            if not needs_refresh:
                continue
            output_path.parent.mkdir(parents=True, exist_ok=True)
            if output_path.exists():
                output_path.chmod(0o644)
            shutil.copyfile(source_path, output_path)
            # jpeg-turbo 3.2 bundles zlib objects; retaining them would collide
            # with the separately force-loaded zlib archive in the final host.
            listed = subprocess.run(['ar', '-t', str(output_path)],
                                    stdout=subprocess.PIPE, stderr=subprocess.PIPE,
                                    text=True, check=False)
            if listed.returncode != 0:
                raise RuntimeError(
                    f"could not list copied archive {output_path}: "
                    f"{listed.stderr.strip()}")
            present_members = [member for member in excluded_members
                               if member in listed.stdout.splitlines()]
            if not present_members:
                continue
            completed = subprocess.run(
                ['ar', '-d', str(output_path), *present_members],
                stdout=subprocess.PIPE, stderr=subprocess.PIPE, text=True, check=False)
            if completed.returncode != 0:
                raise RuntimeError(
                    f"could not remove bundled archive members from {output_path}: "
                    f"{completed.stderr.strip()}")

    def _expand_node_module_targets(self) -> None:
        """Materialize Node Jube module targets from the JSON-owned template.

        Every Node leaf uses the same dynamic-link and PIC contract. Keep that
        contract in one data template instead of duplicating it for each
        extracted module, while each instance retains an explicit source list.
        """
        template = self.config.get('node_module_template')
        instances = self.config.get('node_modules', [])
        if template is None and not instances:
            return
        if not isinstance(template, dict):
            raise ValueError("node_module_template must be an object")
        if not isinstance(instances, list):
            raise ValueError("node_modules must be an array")

        targets = self.config.setdefault('targets', [])
        configured_names = {target.get('name') for target in targets if target.get('name')}
        for instance in instances:
            if not isinstance(instance, dict):
                raise ValueError("each node_modules entry must be an object")
            name = instance.get('name')
            if not isinstance(name, str) or not name:
                raise ValueError("each node_modules entry needs a non-empty name")
            if name in configured_names:
                raise ValueError(f"node_modules target duplicates configured target: {name}")
            source_files = instance.get('source_files')
            if not isinstance(source_files, list) or not source_files:
                raise ValueError(f"node_modules target {name} needs explicit source_files")

            target = copy.deepcopy(template)
            target.update(copy.deepcopy(instance))
            target.setdefault('description', f"External Node Jube module: {name}")
            target.setdefault('target_name', name)
            target.setdefault('target_dir', f"modules/{name}")
            targets.append(target)
            configured_names.add(name)

    def _expand_validation_source_targets(self) -> None:
        """Reuse a shipped module's exact source manifest for a validation DSO.

        The validation image must compile the same sources as its shipped
        archive.  Keeping that relationship declarative prevents a reduced
        probe from silently passing while an unlisted provider leaks upward.
        """
        targets = self.config.get('targets', [])
        configured = {target.get('name'): target for target in targets if target.get('name')}
        inherited_keys = (
            'source_files', 'sources', 'source_patterns', 'exclude_patterns',
            'release_exclude_patterns', 'release_profile_exclude_patterns',
            'objcxx_source_files', 'libraries', 'macos', 'linux', 'windows',
            'defines', 'include',
        )
        for target in targets:
            source_target_name = target.get('validation_source_target')
            if not source_target_name:
                continue
            source_target = configured.get(source_target_name)
            if not source_target:
                raise ValueError(
                    f"Validation target {target.get('name')} references missing source target "
                    f"{source_target_name}")
            for key in inherited_keys:
                if key not in target and key in source_target:
                    target[key] = copy.deepcopy(source_target[key])

    def _parse_external_libraries(self) -> Dict[str, Dict[str, str]]:
        """Parse external library definitions from JSON config

        Logic:
        1. Libraries can be defined at global level
        2. Platform-specific libraries override global settings
        3. Platform can set link:'none' to exclude a globally-defined library
        """
        libraries = {}

        # Step 1: Parse global libraries first
        for lib in self.config.get('libraries', []):
            # Include all libraries that have a 'name' field
            if 'name' in lib:
                libraries[lib['name']] = {
                    'include': lib.get('include', ''),
                    'includes': lib.get('includes', []),
                    'lib': lib.get('lib', ''),
                    'optional': lib.get('optional', False),
                    'link': lib.get('link', 'static'),
                    'build_target': lib.get('build_target')
                }

        # Parse global dev_libraries (development/test-only libraries)
        for lib in self.config.get('dev_libraries', []):
            if 'name' in lib:
                libraries[lib['name']] = {
                    'include': lib.get('include', ''),
                    'lib': lib.get('lib', ''),
                    'optional': lib.get('optional', False),
                    'link': lib.get('link', 'static')
                }

        # Step 1b: Remove libraries excluded by variant (e.g., cli headless build)
        if self.variant:
            variant_config = self.variant_config
            exclude_libs = set(variant_config.get('exclude_libraries', []))
            exclude_macos_libs = set(variant_config.get('exclude_macos_libraries', [])) - set(
                variant_config.get('restore_macos_libraries', []))
            all_excluded = exclude_libs | exclude_macos_libs
            libraries = {k: v for k, v in libraries.items() if k not in all_excluded}

        # Step 2: Apply platform-specific overrides
        platforms_config = self.config.get('platforms', {})

        # Override with Linux-specific libraries if on Linux
        if self.use_linux_config:
            linux_config = platforms_config.get('linux', {})

            # Process Linux-specific libraries
            for lib in linux_config.get('libraries', []):
                if 'name' in lib:
                    if lib.get('link') == 'none':
                        # Remove library if it was globally defined
                        if lib['name'] in libraries:
                            del libraries[lib['name']]
                    else:
                        # Override or add library
                        libraries[lib['name']] = {
                            'include': lib.get('include', ''),
                            'lib': lib.get('lib', ''),
                            'optional': lib.get('optional', False),
                            'link': lib.get('link', 'static')
                        }

            # Process Linux-specific dev_libraries
            for lib in linux_config.get('dev_libraries', []):
                if 'name' in lib:
                    if lib.get('link') == 'none':
                        # Remove library if it was globally defined
                        if lib['name'] in libraries:
                            del libraries[lib['name']]
                    else:
                        # Override or add library
                        libraries[lib['name']] = {
                            'include': lib.get('include', ''),
                            'lib': lib.get('lib', ''),
                            'optional': lib.get('optional', False),
                            'link': lib.get('link', 'static')
                        }

        # Override with macOS-specific libraries if on macOS
        if self.use_macos_config:
            macos_config = platforms_config.get('macos', {})

            # Process macOS-specific libraries
            for lib in macos_config.get('libraries', []):
                if 'name' in lib:
                    if lib.get('link') == 'none':
                        # Remove library if it was globally defined
                        if lib['name'] in libraries:
                            del libraries[lib['name']]
                    else:
                        # Override or add library
                        libraries[lib['name']] = {
                            'include': lib.get('include', ''),
                            'lib': lib.get('lib', ''),
                            'optional': lib.get('optional', False),
                            'link': lib.get('link', 'dynamic')  # Default to dynamic on macOS
                        }

            # Process macOS-specific dev_libraries
            for lib in macos_config.get('dev_libraries', []):
                if 'name' in lib:
                    if lib.get('link') == 'none':
                        # Remove library if it was globally defined
                        if lib['name'] in libraries:
                            del libraries[lib['name']]
                    else:
                        # Override or add library
                        libraries[lib['name']] = {
                            'include': lib.get('include', ''),
                            'lib': lib.get('lib', ''),
                            'optional': lib.get('optional', False),
                            'link': lib.get('link', 'dynamic')  # Default to dynamic on macOS
                        }

        # Override with Windows-specific libraries if on Windows
        if self.use_windows_config:
            windows_config = platforms_config.get('windows', {})

            # Process Windows-specific libraries
            for lib in windows_config.get('libraries', []):
                if 'name' in lib:
                    if lib.get('link') == 'none':
                        # Remove library if it was globally defined
                        if lib['name'] in libraries:
                            del libraries[lib['name']]
                    else:
                        # Override or add library
                        libraries[lib['name']] = {
                            'include': lib.get('include', ''),
                            'lib': lib.get('lib', ''),
                            'optional': lib.get('optional', False),
                            'link': lib.get('link', 'static')
                        }

            # Process Windows-specific dev_libraries
            for lib in windows_config.get('dev_libraries', []):
                if 'name' in lib:
                    if lib.get('link') == 'none':
                        # Remove library if it was globally defined
                        if lib['name'] in libraries:
                            del libraries[lib['name']]
                    else:
                        # Override or add library
                        libraries[lib['name']] = {
                            'include': lib.get('include', ''),
                            'lib': lib.get('lib', ''),
                            'optional': lib.get('optional', False),
                            'link': lib.get('link', 'static')
                        }

        return libraries

    def _is_lambda_input_full_dependent_test(self, target_name: str) -> bool:
        """Check if a test target depends on lambda-data libraries"""
        # Try to match by binary name (with or without .exe and with or without test/ prefix)
        target_binary = target_name + '.exe' if not target_name.endswith('.exe') else target_name
        target_binary_with_path = 'test/' + target_binary

        # Check test_suites - first check if we have 'test' section
        test_config = self.config.get('test', {})
        if 'test_suites' in test_config:
            for suite in test_config['test_suites']:
                if 'tests' in suite:
                    for test in suite['tests']:
                        binary = test.get('binary', '')
                        name = test.get('name', '')
                        dependencies = test.get('dependencies', [])

                        # Check multiple variations: exact binary match, binary with path, or name match
                        if (binary == target_binary or
                            binary == target_binary_with_path or
                            name == target_name):
                            result = any(dep in ['lambda-runtime-full', 'lambda-data'] or
                                      dep.startswith('lambda-runtime-full-') or
                                      dep.startswith('lambda-data-')
                                      for dep in dependencies)
                            return result

        # Also check top-level test_suites (if any)
        if 'test_suites' in self.config:
            for suite in self.config['test_suites']:
                if 'tests' in suite:
                    for test in suite['tests']:
                        binary = test.get('binary', '')
                        name = test.get('name', '')
                        # Check multiple variations: exact binary match, binary with path, or name match
                        if (binary == target_binary or
                            binary == target_binary_with_path or
                            name == target_name):
                            dependencies = test.get('dependencies', [])
                            result = any(dep in ['lambda-runtime-full', 'lambda-data'] or
                                      dep.startswith('lambda-runtime-full-') or
                                      dep.startswith('lambda-data-')
                                      for dep in dependencies)
                            return result

        return False

    def _get_compiler_info(self) -> tuple[str, str]:
        """Get compiler and toolset information based on platform configuration"""
        # Get compiler from config - check for platform-specific config first
        platforms_config = self.config.get('platforms', {})

        # Use platform-specific compiler if available, otherwise use global
        if self.use_windows_config:
            windows_config = platforms_config.get('windows', {})
            compiler = windows_config.get('compiler', self.config.get('compiler', 'clang'))
        else:
            linux_config = platforms_config.get('linux', {})
            if linux_config:
                compiler = linux_config.get('compiler', self.config.get('compiler', 'clang'))
            else:
                compiler = self.config.get('compiler', 'clang')

        # Extract compiler name from path
        compiler_name = os.path.basename(compiler)
        if 'gcc' in compiler_name:
            base_compiler = 'gcc'
        elif 'g++' in compiler_name:
            base_compiler = 'g++'
        elif 'clang' in compiler_name:
            base_compiler = 'clang'
        else:
            base_compiler = 'clang'  # default fallback

        # Map compiler to Premake toolset
        toolset_map = {
            'clang': 'clang',
            'gcc': 'gcc',
            'g++': 'gcc'
        }
        toolset = toolset_map.get(base_compiler, 'clang')

        return base_compiler, toolset

    def _get_build_options(self, base_compiler: str) -> List[str]:
        """Get compiler-specific build options"""
        build_opts = ['-pedantic']

        # Add compiler-specific flags
        if base_compiler in ['gcc', 'g++']:
            build_opts.extend(['-fdiagnostics-color=auto'])
            # gcc doesn't need -fms-extensions and doesn't support -fcolor-diagnostics
        elif base_compiler == 'clang':
            # color=auto (not forced -fcolor-diagnostics) so diagnostics stay
            # plain when the build is redirected to a log file, keeping the
            # error summary free of ANSI escape codes.
            build_opts.extend(['-fms-extensions', '-fdiagnostics-color=auto'])

        # Add global flags from configuration
        global_flags = self.config.get('flags', [])
        for flag in global_flags:
            if flag.startswith('D'):  # Define preprocessor flags
                build_opts.append(f'-{flag}')
            elif flag not in ['pedantic', 'fdiagnostics-color=auto', 'fms-extensions']:  # Avoid duplicates
                build_opts.append(f'-{flag}')

        # Add platform-specific flags
        platforms_config = self.config.get('platforms', {})
        if self.use_windows_config:
            windows_config = platforms_config.get('windows', {})
            platform_flags = windows_config.get('flags', [])
            for flag in platform_flags:
                opt = f'-{flag}' if not flag.startswith('-') else flag
                if opt not in build_opts:
                    build_opts.append(opt)
        elif self.use_linux_config:
            linux_config = platforms_config.get('linux', {})
            platform_flags = linux_config.get('flags', [])
            for flag in platform_flags:
                opt = f'-{flag}' if not flag.startswith('-') else flag
                if opt not in build_opts:
                    build_opts.append(opt)
        elif self.use_macos_config:
            macos_config = platforms_config.get('macos', {})
            platform_flags = macos_config.get('flags', [])
            for flag in platform_flags:
                opt = f'-{flag}' if not flag.startswith('-') else flag
                if opt not in build_opts:
                    build_opts.append(opt)

        return build_opts

    def _apply_variant_overlay(self, variant: str) -> None:
        """Apply a build variant overlay (e.g., 'cli') onto the main config.

        The variant is read from platforms.<variant> and overrides top-level config
        keys like output, source_dirs, source_files, exclude_source_files, includes, and defines.
        This is applied before library parsing so exclude_libraries takes effect.
        """
        platforms_config = self.config.get('platforms', {})
        variant_config = self._resolve_variant(variant)
        if not variant_config:
            elog(f"Warning: variant '{variant}' not found in platforms config, ignoring")
            return

        vlog(f"DEBUG: Applying variant overlay '{variant}'")

        # Override top-level keys if the variant specifies them
        overlay_keys = ['output', 'source_dirs', 'source_files', 'exclude_source_files',
                        'includes', 'object_dir', 'file_rules']
        for key in overlay_keys:
            if key in variant_config:
                vlog(f"DEBUG: Variant override: {key} = {variant_config[key]}")
                self.config[key] = variant_config[key]

        # Keep one parent source list: native hosts describe only their delta.
        for key, extra_key, remove_key in (
                ('source_dirs', 'extra_source_dirs', 'remove_source_dirs'),
                ('source_files', 'extra_source_files', 'remove_source_files')):
            values = self.config.get(key, [])
            removed = set(variant_config.get(remove_key, []))
            self.config[key] = [value for value in values if value not in removed]
            for value in variant_config.get(extra_key, []):
                if value not in self.config[key]:
                    self.config[key].append(value)

        # Variant exclusions on top of the inherited list, so a variant that
        # only drops a few files does not fork the whole exclusion list.
        if 'extra_exclude_source_files' in variant_config:
            self.config['exclude_source_files'] = (
                self.config.get('exclude_source_files', []) +
                variant_config['extra_exclude_source_files'])

        # Merge variant defines into the config (additive)
        if 'defines' in variant_config:
            existing_defines = self.config.get('defines', [])
            for d in variant_config['defines']:
                if d not in existing_defines:
                    existing_defines.append(d)
            self.config['defines'] = existing_defines
            vlog(f"DEBUG: Variant defines: {self.config['defines']}")

        # Store variant build_dir for reference
        if 'build_dir' in variant_config:
            self.config['build_dir'] = variant_config['build_dir']

        # Append additional libraries from variant (e.g., lambda-cst adds its tree-sitter grammars)
        if 'additional_libraries' in variant_config:
            existing_libs = self.config.get('libraries', [])
            for lib in variant_config['additional_libraries']:
                existing_libs.append(lib)
            self.config['libraries'] = existing_libs
            vlog(f"DEBUG: Variant added {len(variant_config['additional_libraries'])} additional libraries")

        self.variant_config = variant_config

    def _resolve_variant(self, variant: str, seen=None) -> Dict[str, Any]:
        """Resolve a profile's parent before applying its source and link deltas."""
        profiles = self.config.get('platforms', {})
        if variant not in profiles:
            return {}
        seen = set() if seen is None else seen
        if variant in seen:
            raise ValueError(f"Cyclic build variant inheritance: {variant}")
        seen.add(variant)
        child = profiles[variant]
        parent = self._resolve_variant(child['extends'], seen) if 'extends' in child else {}
        resolved = copy.deepcopy(parent)
        additive = {'defines', 'extra_source_dirs', 'remove_source_dirs',
                    'extra_source_files', 'remove_source_files',
                    'extra_exclude_source_files', 'additional_libraries',
                    'exclude_libraries', 'exclude_macos_libraries',
                    'restore_macos_libraries', 'exclude_source_globs'}
        for key, value in child.items():
            if key == 'extends':
                continue
            if key in additive:
                resolved[key] = copy.deepcopy(resolved.get(key, []))
                for entry in value:
                    if entry not in resolved[key]:
                        resolved[key].append(copy.deepcopy(entry))
            else:
                resolved[key] = copy.deepcopy(value)
        seen.remove(variant)
        return resolved

    def _release_excluded_libraries(self) -> set[str]:
        """Return archives intentionally omitted by a configuration overlay."""
        return set(self.config.get('release_exclude_libraries', []))

    def _get_consolidated_includes(self) -> List[str]:
        """Get consolidated include directories from global and platform-specific configurations"""
        includes = []

        # Source providers expose the same headers in every executable variant.
        for library in self.external_libraries.values():
            includes.extend(library.get('includes', []))

        # Add global includes first
        global_includes = self.config.get('includes', [])
        includes.extend(global_includes)

        # Add platform-specific includes
        platforms_config = self.config.get('platforms', {})

        if self.use_linux_config:
            linux_config = platforms_config.get('linux', {})
            includes.extend(linux_config.get('includes', []))
            packages = linux_config.get('pkg_config_includes', [])
            if packages and self._linux_pkg_config_includes is None:
                # pkg-config supplies multiarch paths such as glibconfig.h's directory.
                result = subprocess.run(
                    ['pkg-config', '--cflags-only-I', *packages],
                    capture_output=True, text=True,
                )
                if result.returncode != 0:
                    raise RuntimeError(f"pkg-config include lookup failed for {packages}: {result.stderr.strip()}")
                self._linux_pkg_config_includes = [
                    flag[2:] for flag in shlex.split(result.stdout)
                    if flag.startswith('-I') and len(flag) > 2
                ]
            includes.extend(self._linux_pkg_config_includes or [])
        elif self.use_macos_config:
            macos_config = platforms_config.get('macos', {})
            macos_includes = macos_config.get('includes', [])
            includes.extend(macos_includes)
        elif self.use_windows_config:
            windows_config = platforms_config.get('windows', {})
            windows_includes = windows_config.get('includes', [])
            includes.extend(windows_includes)

        # Remove duplicates while preserving order
        seen = set()
        unique_includes = []
        for include in includes:
            if include and include not in seen:
                unique_includes.append(include)
                seen.add(include)

        return unique_includes

    def parse_config(self) -> Dict[str, Any]:
        """Parse build_lambda_config.json and extract configuration"""
        try:
            return self.config
        except FileNotFoundError:
            elog(f"Error: Configuration file not found")
            sys.exit(1)
        except json.JSONDecodeError as e:
            elog(f"Error: Invalid JSON: {e}")
            sys.exit(1)

    def _get_platform_info(self) -> tuple[str, List[str]]:
        """Get platform and architecture information"""
        # For simplicity, don't specify architecture to avoid -m64 issues on ARM64
        platforms = ['native']

        return 'native', platforms

    def _get_language_info(self, target: Dict[str, Any] = None) -> tuple[str, str, bool]:
        """Get language information from target or global configuration

        Returns: (language_type, standard_version, needs_cpp_stdlib)
        Examples: ("C++", "c++17", True), ("C", "c17", False)
        """
        # Get language from target first, then global config
        lang = None
        if target:
            lang = target.get('lang')
        if not lang:
            lang = self.config.get('lang', 'c++17')

        # Parse language and standard
        if lang.startswith('c++'):
            return "C++", lang, True
        elif (lang.startswith('c') and lang[1:].isdigit()) or \
                (lang.startswith('gnu') and lang[3:].isdigit()):
            return "C", lang, False
        else:
            # Fallback: detect from source files if target provided
            if target:
                source_files = target.get('source_files', [])
                has_cpp = any(f.endswith('.cpp') for f in source_files)
                if has_cpp:
                    return "C++", "c++17", True
                else:
                    return "C", "c17", False
            else:
                return "C++", "c++17", True

    def _get_cpp_standard(self, target: Dict[str, Any] = None) -> str:
        """Get the C++ standard version from configuration

        Checks multiple sources in order of preference:
        1. Target-specific lang field
        2. Global lang field
        3. Global cpp_flags for -std=c++XX
        4. Platform-specific cpp_flags
        5. Default to c++17
        """
        # Use the new language info function
        _, standard, _ = self._get_language_info(target)
        return standard

    def generate_archive_link_deps(self) -> None:
        """Make gmake relink a binary when a static archive or export list in its linkoptions changes."""
        self.premake_content.extend([
            '-- Premake lists only sibling projects in LDDEPS, but external archives such',
            '-- as the tree-sitter grammars, MIR and RE2 reach the linker through',
            '-- linkoptions (-Wl,-force_load,<lib>.a, GNU link groups, plain paths), so a',
            '-- rebuilt archive never relinked its binary. List those archives as well,',
            '-- and the host export list (.sym), so an allowlist edit relinks the host.',
            'do',
            '    local gmake = require("gmake")',
            '    -- premake 5.0-beta5+ emits LDDEPS from gmake.cpp.ldDeps; the legacy gmake',
            '    -- of beta4 and earlier (beta2 in the Linux CI image) emits it from gmake.ldDeps',
            '    local legacy = not (gmake.cpp and gmake.cpp.ldDeps)',
            '    local scope = legacy and gmake or gmake.cpp',
            '    if scope.ldDeps then',
            '        premake.override(scope, "ldDeps", function(base, cfg, toolset)',
            '            base(cfg, toolset)',
            '            -- archiving a static library reads no other archive',
            '            if cfg.kind == premake.STATICLIB then return end',
            '            local archives = {}',
            '            for _, option in ipairs(cfg.linkoptions) do',
            '                -- "=" separates --dynamic-list=<file> from its operand',
            '                for token in option:gmatch("[^%s,=]+") do',
            '                    if (token:find("%.a$") or token:find("%.sym$") or token:find("%.plist$")) and',
            '                            not token:find("^%-") and',
            '                            not table.contains(archives, token) then',
            '                        table.insert(archives, token)',
            '                    end',
            '                end',
            '            end',
            '            if #archives > 0 then',
            '                premake.outln((legacy and "  " or "") .. "LDDEPS +=" ..',
            '                    gmake.list(premake.esc(archives)))',
            '            end',
            '        end)',
            '    else',
            '        premake.warn("gmake has no ldDeps hook; rebuilt static archives will not relink")',
            '    end',
            'end',
            '',
        ])

    def generate_windows_archive_rebuild(self) -> None:
        """Replace Windows gmake archives only when their link recipe runs."""
        if not self.use_windows_config:
            return
        self.premake_content.extend([
            '-- Premake beta2 runs prelink beside the target, and {DELETE} becomes',
            '-- cmd.exe del even when MSYS2 gmake executes recipes with /bin/sh.',
            'do',
            '    local gmake = require("gmake")',
            '    local scope = gmake.cpp and gmake.cpp.linkCmd and gmake.cpp or gmake',
            '    if not scope.linkCmd then error("gmake linkCmd hook unavailable") end',
            '    premake.override(scope, "linkCmd", function(base, cfg, toolset)',
            '        base(cfg, toolset)',
            '        if cfg.kind == premake.STATICLIB then',
            '            premake.outln(\'  LINKCMD = rm -f "$@" && $(AR) -rcs "$@" $(OBJECTS)\')',
            '        end',
            '    end)',
            'end',
            '',
        ])

    def _premake_location(self) -> str:
        """Directory, relative to the premake file, where gmake makefiles land."""
        if self.variant_config.get('premake_location'):
            return self.variant_config['premake_location']
        if self.config.get('platform', 'macOS') == 'Linux_x64':
            return 'build_linux/test'
        return 'build/premake'

    def _host_export_link_options(self) -> List[str]:
        """Restrict the host's dynamic exports to the D9.4.6 allowlist.

        Jube modules resolve host symbols at load time; every other global
        stays unexported, so dead stripping and LTO may drop it. The linker
        file is written by generate_premake_file, keeping generation pure.
        """
        self.host_export_file = None
        if 'LAMBDA_NO_JUBE' in self.config.get('defines', []):
            return []  # no Jube loader: nothing may resolve against this host
        if self.use_macos_config:
            platform_name, prefix = 'macos', '_'
        elif self.use_linux_config:
            platform_name, prefix = 'linux', ''
        else:
            return []  # Windows keeps its --export-all-symbols import library
        names = [prefix + name for name in read_host_export_list()]
        file_name = f'lambda_host_exports.{platform_name}.sym'
        if self.use_macos_config:
            text = ''.join(f'{name}\n' for name in names)
            option = f'-Wl,-exported_symbols_list,{file_name}'
        else:
            # a dynamic list matches mangled names outside extern "C++" blocks
            text = '{\n' + ''.join(f'    {name};\n' for name in names) + '};\n'
            option = f'-Wl,--dynamic-list={file_name}'
        self.host_export_file = (os.path.join(self._premake_location(), file_name), text)
        return [f'    linkoptions {{ "{option}" }}', '    ']

    def _write_host_export_file(self, output_path: str) -> None:
        """Write the host export list beside the makefiles, only when it changed:
        the LDDEPS hook relinks the host whenever this file is newer."""
        if not self.host_export_file:
            return
        relative_path, text = self.host_export_file
        path = os.path.join(os.path.dirname(output_path), relative_path)
        try:
            with open(path, 'r', encoding='utf-8') as f:
                if f.read() == text:
                    return
        except OSError:
            pass
        os.makedirs(os.path.dirname(path), exist_ok=True)
        with open(path, 'w', encoding='utf-8') as f:
            f.write(text)
        vlog(f"Wrote host export list: {path}")

    def generate_workspace(self) -> None:
        """Generate the main workspace configuration"""
        vlog("DEBUG: Generating workspace configuration...")

        # Get workspace name from config or default
        workspace_name = self.config.get('workspace_name', 'Lambda')
        output = self.config.get('output', 'lambda.exe')
        startup_project = output.replace('.exe', '')
        if not self.variant and any(target.get('name') == 'lambda-exe'
                                    for target in self.config.get('targets', [])):
            startup_project = 'lambda-exe'

        vlog(f"DEBUG: workspace_name={workspace_name}, output={output}, startup_project={startup_project}")

        # Get compiler information
        base_compiler, toolset = self._get_compiler_info()
        vlog(f"DEBUG: base_compiler={base_compiler}, toolset={toolset}")

        # Get platform and architecture information
        arch, platforms = self._get_platform_info()
        vlog(f"DEBUG: arch={arch}, platforms={platforms}")

        platform_str = ', '.join([f'"{p}"' for p in platforms])

        platform_config = self.config.get('platform', 'macOS')
        location = self._premake_location()
        vlog(f"DEBUG: platform_config={platform_config}, location={location}")

        self.premake_content.extend([
            f'workspace "{workspace_name}"',
            '    configurations { "debug", "debug_asan", "release", "release_profile", "coverage" }',
            f'    platforms {{ {platform_str} }}',
            f'    location "{location}"',
            f'    startproject "{startup_project}"',
            f'    toolset "{toolset}"',
            '    ',
            '    -- Global settings',
            '    cppdialect "C++17"',
            '    cdialect "C11"',
            '    warnings "Extra"',
            '    ',
        ])

        # Fixed archive paths must never contain objects from another source selection.
        identity = hashlib.sha256(json.dumps({
            'config': self.config, 'variant': self.variant,
            'roots': [str(Path(__file__).resolve().parent.parent),
                      *(str(root) for root in sibling_roots())],
            'architecture': self.target_architecture,
            'platform': [self.use_macos_config, self.use_linux_config, self.use_windows_config],
        }, sort_keys=True).encode()).hexdigest()
        checker = Path(__file__).resolve().with_name('check_host_build_identity.py').as_posix()
        check = ('LAMBDA_BUILD_IDENTITY := $(shell ' + shlex.quote(sys.executable) + ' ' +
                 shlex.quote(checker) + ' --objects "$(OBJDIR)" --target "$(TARGET)" --identity ' + identity + '-$(config))')
        self.premake_content.extend([
            'do',
            '    local gmake = require("gmake")',
            '    local scope = gmake.cpp or gmake',
            '    if not scope.cleanRules then error("gmake cleanRules hook unavailable") end',
            '    premake.override(scope, "cleanRules", function(base, ...)',
            '        base(...)',
            '        premake.outln(' + json.dumps(check) + ')',
            '        premake.outln("ifneq ($(LAMBDA_BUILD_IDENTITY),ok)")',
            '        premake.outln("$(error host build identity check failed)")',
            '        premake.outln("endif")',
            '    end)',
            'end',
        ])

        debug_platform = self.config.get('platforms', {}).get('debug', {})
        debug_defines = ['DEBUG', *debug_platform.get('defines', [])]
        debug_defines_lua = ', '.join(f'"{define}"' for define in debug_defines)
        debug_configurations_filter = 'configurations:debug or debug_asan or coverage'
        self.premake_content.extend([
            '    filter "configurations:debug"',
            f'        defines {{ {debug_defines_lua} }}',
            '        symbols "On"',
            '        optimize "Speed"   -- -O3 for the ordinary debug build',
            '        buildoptions { "-fno-omit-frame-pointer" }',
            '    filter "configurations:debug_asan"',
            '        defines { "DEBUG" }',
            '        symbols "On"',
            '        -- -Og keeps sanitizer debugging practical while avoiding the O0 runtime penalty.',
            '        buildoptions { "-Og", "-fno-omit-frame-pointer" }',
            '    filter "configurations:coverage"',
            '        defines { "DEBUG" }',
            '        symbols "On"',
            '        optimize "Off"',
            '        buildoptions { "-fprofile-instr-generate", "-fcoverage-mapping", "-fno-omit-frame-pointer" }',
            '        linkoptions { "-fprofile-instr-generate" }',
        ])

        # apply the configured Windows stack reserve to the default debug binary;
        if self.use_windows_config:
            self.premake_content.append(f'    filter "{debug_configurations_filter}"')

        # Add Windows-specific linker flags to debug configuration
        if self.use_windows_config:
            platforms_config = self.config.get('platforms', {})
            windows_config = platforms_config.get('windows', {})
            linker_flags = windows_config.get('linker_flags', [])
            vlog(f"DEBUG: Adding Windows linker flags to Debug configuration: {linker_flags}")

            if linker_flags:
                self.premake_content.append('        linkoptions {')
                for flag in linker_flags:
                    if flag.startswith('l'):
                        # Library flags start with 'l' (like lwinmm)
                        self.premake_content.append(f'            "-{flag}",')
                        vlog(f"DEBUG: Added Windows library flag to Debug: -{flag}")
                    elif flag.startswith('Wl,'):
                        # Linker options start with 'Wl,'
                        self.premake_content.append(f'            "-{flag}",')
                        vlog(f"DEBUG: Added Windows linker option to Debug: -{flag}")
                    else:
                        # Other flags like 'static', 'static-libgcc'
                        self.premake_content.append(f'            "-{flag}",')
                        vlog(f"DEBUG: Added Windows other flag to Debug: -{flag}")
                self.premake_content.extend([
                    '        }',
                ])
                vlog("DEBUG: Added Windows linker flags to Debug configuration")

        self.premake_content.extend([
            '    ',
        ])

        vlog("DEBUG: Added Debug configuration filter")

        # Check if sanitizer should be disabled for linux platform
        platforms_config = self.config.get('platforms', {})
        linux_config = platforms_config.get('linux', {})
        disable_sanitizer = linux_config.get('disable_sanitizer', False)

        vlog(f"DEBUG: platforms_config keys: {list(platforms_config.keys())}")
        vlog(f"DEBUG: linux_config: {linux_config}")
        vlog(f"DEBUG: disable_sanitizer: {disable_sanitizer}")

        # AddressSanitizer is applied to the debug_asan host via
        # enable_sanitizer_main. Test executables opt in separately with
        # enable_sanitizer_tests.
        if not disable_sanitizer:
            vlog("DEBUG: AddressSanitizer is enabled for the debug_asan host")
        else:
            self.premake_content.extend([
                '    -- AddressSanitizer disabled for Linux platform',
                '    ',
            ])
            vlog("DEBUG: AddressSanitizer disabled")

        # Release configuration with size optimizations
        # Clang names full LTO explicitly; GCC uses its standard LTO mode.
        linux_uses_clang = self.use_linux_config and base_compiler == 'clang'
        lto_flag = '"-flto=full"' if (self.use_macos_config or linux_uses_clang) else '"-flto"'

        def add_release_link_options(strip_locals=True):
            # strip_locals=False is for release_profile: stripping local symbols
            # makes static functions unresolvable in a sampled profile (they
            # symbolicate as bare "???" addresses), which defeats the whole
            # point of a configuration that exists to profile optimized code.
            # Code generation is identical either way -- only the symbol table
            # kept in the binary differs.
            strip_all_option = ['            "-Wl,--strip-all",'] if strip_locals else [
                '            -- local symbols deliberately kept for profiling',
            ]
            if self.use_macos_config:
                self.premake_content.extend([
                    '        -- macOS: strip dead code and symbols with full LTO',
                    '        linkoptions {',
                    f'            {lto_flag},',
                    '            "-Wl,-dead_strip",',
                    '            -- no -export_dynamic: the host exports only its D9.4.6',
                    '            -- allowlist, so every other global stays dead-strippable',
                ] + ([
                    '            "-Wl,-x",  -- Strip local symbols',
                ] if strip_locals else [
                    '            -- local symbols deliberately kept: profilers need them to',
                    '            -- name static functions in sampled stacks',
                ]) + [
                    '        }',
                ])
            elif self.use_linux_config:
                if base_compiler == 'clang':
                    # use LLD when available for Clang LTO
                    import shutil
                    has_lld = shutil.which('lld') is not None or shutil.which('ld.lld') is not None
                    if has_lld:
                        self.premake_content.extend([
                            '        -- Linux/Clang: strip dead code and symbols with full LTO + LLD',
                            '        linkoptions {',
                            f'            {lto_flag},',
                            '            "-fuse-ld=lld",',
                            '            "-Wl,--gc-sections",',
                        ] + strip_all_option + [
                            '        }',
                        ])
                    else:
                        self.premake_content.extend([
                            '        -- Linux/Clang: strip dead code and symbols (lld not available, using default linker)',
                            '        linkoptions {',
                            f'            {lto_flag},',
                            '            "-Wl,--gc-sections",',
                        ] + strip_all_option + [
                            '        }',
                        ])
                else:
                    self.premake_content.extend([
                        '        -- Linux/GCC: strip dead code and symbols with LTO',
                        '        linkoptions {',
                        '            "-flto",',
                        '            "-Wl,--gc-sections",',
                    ] + strip_all_option + [
                        '        }',
                    ])
            elif self.use_windows_config:
                self.premake_content.extend([
                    '        -- Windows: strip dead code with LTO + platform flags',
                    '        linkoptions {',
                    '            "-flto",',
                    '            "-Wl,--gc-sections",',
                ] + (['            "-s",  -- Strip symbols'] if strip_locals else [
                    '            -- symbols deliberately kept for profiling',
                ]) + [
                    '            "-Wl,--stack,8388608",  -- 8 MB stack (match debug config)',
                    '            "-Wl,--subsystem,console",',
                    '            "-static-libgcc",',
                    '            "-static-libstdc++",',
                    '        }',
                ])

        # Hidden by default (D9.4.6): a host symbol a Jube module needs is opened
        # by its LAMBDA_*_API marker plus an entry in lambda/jube/jube_host_exports.txt.
        release_visibility_options = [
            '            "-fvisibility=hidden",',
            '            "-fvisibility-inlines-hidden",',
        ]
        # Clang's AArch64 driver accepts -mcpu=native but rejects the x86
        # -march=native spelling; select the native ISA switch for the host
        # architecture so Linux release builds remain portable across runners.
        host_machine = platform.machine().lower()
        native_isa_flag = '"-mcpu=native"' if self.use_linux_config and \
            host_machine in ('aarch64', 'arm64') else '"-march=native"'
        self.premake_content.extend([
            '    filter "configurations:release"',
            '        defines { "NDEBUG"' +
            ''.join(f', "{define}"' for define in self.config.get('release_defines', [])) + ' }',
            '        symbols "Off"',
            '        optimize "Speed"   -- -O3 (honors build_lambda_config.json release intent)',
            f'        -- Dead code elimination, LTO, and native-ISA auto-vectorization',
            '        buildoptions {',
            f'            {lto_flag},',
            '            "-ffunction-sections",',
            '            "-fdata-sections",',
        ] + release_visibility_options + [
            f'            -- {native_isa_flag}: a build-from-source binary targets the local CPU, so the',
            '            -- numeric kernels auto-vectorize to the widest available ISA. Drop to a',
            '            -- baseline architecture flag if ever shipping prebuilt binaries.',
            f'            {native_isa_flag},',
            '        }',
        ])
        add_release_link_options()

        self.premake_content.extend([
            '    ',
            '    filter "configurations:release_profile"',
            '        defines { "NDEBUG", "LAMBDA_JS_EXEC_PROFILE"' +
            ''.join(f', "{define}"' for define in (
                self.config.get('release_defines', []) +
                self.config.get('release_profile_defines', []))) + ' }',
            '        -- LAMBDA_JS_EXEC_PROFILE: keep JS execution instrumentation in an optimized build',
            '        symbols "Off"',
            '        optimize "Speed"   -- -O3 (honors build_lambda_config.json release intent)',
            f'        -- Dead code elimination, LTO, and native-ISA auto-vectorization',
            '        buildoptions {',
            f'            {lto_flag},',
            '            "-ffunction-sections",',
            '            "-fdata-sections",',
        ] + release_visibility_options + [
            f'            {native_isa_flag},',
            '        }',
        ])
        # release_profile keeps local symbols: a sampled profile cannot name
        # static functions without them, and profiling is this config's purpose.
        add_release_link_options(strip_locals=False)

        self.premake_content.extend([
            '    ',
        ])

        # Note: Windows linker flags are now added to Debug configuration above, not globally
        if self.use_linux_config or platform_config == 'Linux_x64' or 'linux' in output.lower():
            self.premake_content.extend([
                '    -- Native Linux build settings',
                f'    toolset "{toolset}"',
                '    defines { "LINUX", "_GNU_SOURCE", "NATIVE_LINUX_BUILD" }',
                '    ',
            ])

            # Add library search paths for Linux dependencies
            lib_dirs = self.config.get('lib_dirs', self.config.get('library_dirs', []))
            if lib_dirs:
                lib_dirs_str = ', '.join([f'"{d}"' for d in lib_dirs])
                self.premake_content.append(f'        libdirs {{ {lib_dirs_str} }}')

        self.premake_content.extend([
            '    ',
            '    filter {}',
            ''
        ])

    def generate_library_projects(self) -> None:
        """Generate static library projects from JSON config"""
        # Handle new lib_project format (for cross-platform builds)
        lib_project = self.config.get('lib_project', {})
        if lib_project:
            self._generate_lib_project(lib_project)

        # Handle old libraries format (backward compatibility)
        libraries = self.config.get('libraries', [])

        for lib in libraries:
            # Handle both string and object formats
            if isinstance(lib, str):
                # String format: just library name, skip processing
                continue
            elif isinstance(lib, dict):
                lib_name = lib.get('name', '')
                link_type = lib.get('link', 'static')

                # Skip external libraries
                if link_type in ['dynamic', 'static'] and 'sources' not in lib:
                    continue

    def _static_lib_rebuild_lines(self, kind: str) -> List[str]:
        """`ar -rcs` only adds or replaces members, so an object whose source
        was deleted or renamed survives in an archive and can duplicate a moved
        symbol at link time. Rebuild every static archive from scratch."""
        if kind != "StaticLib":
            return []
        if self.use_windows_config:
            # The gmake linker recipe removes the old archive just before ar runs.
            return []
        return [
            '    prelinkcommands {',
            '        \'{DELETE} "%{cfg.buildtarget.abspath}"\',',
            '    }',
            '    ',
        ]

    def _generate_lib_project(self, lib_project: Dict[str, Any]) -> None:
        """Generate a static library project from lib_project configuration"""
        name = lib_project.get('name', 'library')
        kind = lib_project.get('kind', 'StaticLib')
        language = lib_project.get('language', 'C')
        target_dir = lib_project.get('target_dir', 'build/lib')
        files = lib_project.get('files', [])

        self.premake_content.extend([
            '',
            f'project "{name}"',
            f'    kind "{kind}"',
            f'    language "{language}"',
            f'    targetdir "{target_dir}"',
            f'    objdir "build/obj/%{{prj.name}}"',
            '    ',
        ])
        self.premake_content.extend(self._static_lib_rebuild_lines(kind))

        # Add source files
        if files:
            self.premake_content.append('    files {')
            for file in files:
                self.premake_content.append(f'        "{file}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add include directories
        consolidated_includes = self._get_consolidated_includes()
        include_dirs = self.config.get('include_dirs', [])

        # Combine legacy include_dirs with new consolidated includes
        all_includes = consolidated_includes + include_dirs

        # Remove duplicates while preserving order
        seen = set()
        unique_includes = []
        for include in all_includes:
            if include and include not in seen:
                unique_includes.append(include)
                seen.add(include)

        if unique_includes:
            self.premake_content.append('    includedirs {')
            for include_dir in unique_includes:
                self.premake_content.append(f'        "{include_dir}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add library directories
        lib_dirs = self.config.get('lib_dirs', [])
        if lib_dirs:
            self.premake_content.append('    libdirs {')
            for lib_dir in lib_dirs:
                self.premake_content.append(f'        "{lib_dir}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add build options
        cflags = self.config.get('cflags', [])
        cxxflags = self.config.get('cxxflags', [])

        if cflags:
            self.premake_content.extend([
                '    filter "files:**.c"',
                '        buildoptions {'
            ])
            for flag in cflags:
                self.premake_content.append(f'            "{flag}",')
            self.premake_content.extend([
                '        }',
                '    '
            ])

        if cxxflags:
            self.premake_content.extend([
                '    filter "files:**.cpp"',
                '        buildoptions {'
            ])
            for flag in cxxflags:
                self.premake_content.append(f'            "{flag}",')
            self.premake_content.extend([
                '        }',
                '    '
            ])

        # Add defines
        defines = self.config.get('defines', [])
        if defines:
            self.premake_content.extend([
                '    defines {'
            ])
            for define in defines:
                self.premake_content.append(f'        "{define}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add platform-specific settings
        platform = self.config.get('platform', '')
        if platform == 'Linux_x64':
            self.premake_content.extend([
                f'    filter "platforms:{platform}"',
                '        system "linux"',
                '        architecture "x64"',
                '        toolset "gcc"',
                '        gccprefix "x86_64-linux-gnu-"',
                '    '
            ])

        self.premake_content.extend([
            '    filter {}',
            '    '
        ])

    def generate_complex_libraries(self) -> None:
        """Generate complex library projects and executable targets"""
        targets = self.config.get('targets', [])

        for lib in targets:
            # Imported provider manifests describe link closure, not local builds.
            if lib.get('build_owner') not in (None, 'lambda'):
                continue
            only_variants = lib.get('only_variants', [])
            if only_variants and self.variant not in only_variants:
                continue
            # Every configured target is a library; name-gating prevented small shared
            # support libraries from being expressed without pulling the monolithic input target.
            self._generate_complex_library(lib)

    def _target_libraries_for_platform(self, target: Dict[str, Any]) -> List[str]:
        libraries = list(target.get('libraries', []))
        platform_overrides = {}
        if self.use_macos_config:
            platform_overrides = target.get('macos', {})
        elif self.use_windows_config:
            platform_overrides = target.get('windows', {})
        elif self.use_linux_config:
            platform_overrides = target.get('linux', {})

        for library in platform_overrides.get('additional_libraries', []):
            if library not in libraries:
                libraries.append(library)
        excluded = set(platform_overrides.get('exclude_libraries', []))
        resolved = []
        for library in libraries:
            if library in excluded:
                continue
            info = self.external_libraries.get(library)
            # Feature-probed sources must not pull an absent optional archive into the link.
            if info and not optional_library_available(info):
                continue
            resolved.append(library)
        return resolved

    def _external_library_for_target(self, target: Dict[str, Any], name: str) -> Dict[str, Any]:
        """Apply a target-local link override without changing executable linkage."""
        library = self.external_libraries[name]
        overrides = {}
        if target.get('validation_source_target'):
            overrides.update(self.config.get('validation_external_library_overrides', {}))
        overrides.update(target.get('external_library_overrides', {}))
        override = overrides.get(name, {})
        if not override:
            return library
        resolved = dict(library)
        resolved.update(override)
        return resolved

    def _sibling_archive(self, project_name: str) -> Optional[str]:
        """Return an owner-built archive for a concrete provider project."""
        input_root, radiant_root = sibling_roots()
        providers = {
            'lambda-data-cpp': (input_root, 'liblambda-input.a'),
            'lambda-lib-cpp': (input_root, 'liblambda-lib.a'),
            'radiant-cpp': (radiant_root, 'libradiant.a'),
        }
        provider = providers.get(project_name)
        if provider:
            return str(provider[0] / 'build/lib/%{cfg.buildcfg}' / provider[1])
        if project_name in ('lambda-rt-cpp', 'lambda-radiant-adapter-cpp'):
            return str(Path(__file__).resolve().parent.parent / f'build/lib/%{{cfg.platform}}/%{{cfg.buildcfg}}/lib{project_name}.a')
        return None

    def _internal_static_archive(self, project_name: str) -> str:
        """Resolve configured archive directories for explicit linker groups too."""
        sibling = self._sibling_archive(project_name)
        if sibling:
            return sibling
        target_name = project_name[:-4] if project_name.endswith('-cpp') else project_name
        target = next((target for target in self.config.get('targets', [])
                       if target.get('name') == target_name), {})
        directory = target.get('target_dir', 'build/lib').rstrip('/')
        prefix = target.get('target_prefix', 'lib')
        output = target.get('target_name', project_name)
        filename = f'{prefix}{output}.a'
        if directory == 'build/lib':
            return f'../lib/{filename}'
        return f'{directory}/{filename}' if os.path.isabs(directory) else f'../../{directory}/{filename}'

    def _executable_external_dependencies(self, target: Dict[str, Any]) -> List[str]:
        """Return the ordered static/dynamic external closure for an executable.

        Static archives do not carry their own link requirements.  A final
        executable therefore has to name the platform-filtered requirements of
        every reachable internal module after those module archives.  Keep the
        configured traversal order: it is also the dependency order expected by
        the static third-party libraries.
        """
        ordered = []
        seen_targets = set()
        seen_external = set()
        configured_targets = {
            item.get('name'): item for item in self.config.get('targets', [])
            if item.get('name')
        }

        def visit(current: Dict[str, Any]) -> None:
            name = current.get('name')
            if name in seen_targets:
                return
            seen_targets.add(name)
            for dependency in self._target_libraries_for_platform(current):
                if dependency in self.external_libraries:
                    if dependency not in seen_external:
                        ordered.append(dependency)
                        seen_external.add(dependency)
                    # source-built external archives also own link requirements (e.g. archive codecs).
                    provider = configured_targets.get(self.external_libraries[dependency].get('build_target'))
                    if provider:
                        visit(provider)
                    continue
                child = configured_targets.get(dependency)
                if child:
                    visit(child)

        visit(target)
        return ordered

    def _emit_library_build_dependencies(self, libraries: List[str]) -> None:
        """Build configured source providers before consumers link their archives."""
        providers = []
        for name in libraries:
            provider = self.external_libraries.get(name, {}).get('build_target')
            if provider and provider not in ('re2', 'lambda-archive-readers', 'lambda-image-codecs') and provider not in providers:
                providers.append(provider)
        if providers:
            self.premake_content.append(
                '    dependson { ' + ', '.join(json.dumps(p) for p in providers) + ' }')

    def _generate_complex_library(self, lib: Dict[str, Any]) -> None:
        """Generate complex library with multiple source files and dependencies"""
        lib_name = lib['name']
        # Handle both 'sources' (targets) and 'source_files' (libraries) field names
        source_files = lib.get('source_files', []) or lib.get('sources', [])
        source_patterns = lib.get('source_patterns', [])
        dependencies = self._target_libraries_for_platform(lib)

        # Separate C and C++ files
        c_files = [f for f in source_files if f.endswith('.c')]
        cpp_files = [f for f in source_files if f.endswith('.cpp')]
        has_c_pattern = any('*.c' in pattern for pattern in source_patterns)
        has_cpp_pattern = any('*.cpp' in pattern for pattern in source_patterns)

        # If we have both C and C++ files, create a single C++ project that includes all files
        # No need for separate -c project since C++ project already includes C files for proper linking
        if (c_files or has_c_pattern) and (cpp_files or has_cpp_pattern) and not lib.get('single_project', False):
            # Create C++ project - include ALL C files for proper linking
            all_files = cpp_files + c_files
            self._create_language_project(lib, all_files, source_patterns, dependencies,
                                          "C++", f"{lib_name}-cpp")
            # Create main project that links to the cpp project
            self._create_wrapper_project(lib_name, [f"{lib_name}-cpp"], lib)
        else:
            # Single language project
            language = "C++" if cpp_files or any('*.cpp' in pattern for pattern in source_patterns) else "C"
            self._create_language_project(lib, source_files, source_patterns, dependencies,
                                          language, lib_name)

    def _emit_file_rules(self, rules):
        for rule in rules:
            for pattern in rule['files']:
                # Premake file filters match workspace-relative source paths.
                if os.path.isabs(pattern):
                    pattern = Path(os.path.relpath(pattern, Path(__file__).resolve().parent.parent)).as_posix()
                self.premake_content.append(f'    filter {json.dumps("files:" + pattern)}')
                for key, directive in (('defines', 'defines'), ('build_options', 'buildoptions'),
                                       ('includes', 'includedirs')):
                    values = rule.get(key, [])
                    if values:
                        self.premake_content.append(
                            f'        {directive} {{ ' + ', '.join(json.dumps(v) for v in values) + ' }')
        self.premake_content.append('    filter {}')

    def _emit_host_sanitizer_options(self) -> None:
        platform = 'windows' if self.use_windows_config else 'linux'
        platform_config = self.config.get('platforms', {}).get(platform, {})
        if not self.config.get('enable_sanitizer_main', False) or \
                platform_config.get('disable_sanitizer', self.use_windows_config):
            return
        # The split host links instrumented owner archives in this profile.
        self.premake_content.extend([
            '    filter "configurations:debug_asan"',
            '        buildoptions { "-fsanitize=address" }',
            '        linkoptions { "-fsanitize=address" }',
            '    filter {}',
        ])

    def _create_language_project(self, lib: Dict[str, Any], source_files: List[str],
                               source_patterns: List[str], dependencies: List[str],
                               language: str, project_name: str) -> None:
        """Create a single-language project"""
        # Get language info from the lib target configuration
        detected_language, standard, needs_cpp_stdlib = self._get_language_info(lib)

        # For split projects (with -c or -cpp suffix), respect the passed language parameter
        # Otherwise, use detected language from configuration
        if project_name.endswith('-c') or project_name.endswith('-cpp'):
            # This is a split project, use the explicitly passed language
            if language == "C":
                detected_language = "C"
                standard = "c17"  # Use C17 standard for C projects
                needs_cpp_stdlib = False
            elif language == "C++":
                # Keep the original C++ settings from the library
                pass
            # Use the explicitly passed language for split projects
            final_language = language
        else:
            # Use detected language if different from passed language for non-split projects
            if detected_language != language:
                final_language = detected_language
            else:
                final_language = language

        # Determine library type based on link attribute
        link_type = lib.get('link', 'static')

        # Force DLL for lambda-data on Windows to avoid static library dependency issues
        # if self.use_windows_config and project_name.startswith('lambda-data'):
        #     link_type = 'dynamic'

        if link_type == 'executable':
            kind = "ConsoleApp"
        else:
            kind = "SharedLib" if link_type == 'dynamic' else "StaticLib"

        self.premake_content.extend([
            f'project "{project_name}"',
            f'    kind "{kind}"',
            f'    language "{final_language}"',
            f'    targetdir "{lib.get("target_dir", "build/lib")}"',
            f'    objdir "{lib.get("obj_dir", "build/obj/%{prj.name}")}"',
            '    ',
        ])
        self.premake_content.extend(self._static_lib_rebuild_lines(kind))
        if link_type == 'executable':
            self.premake_content.append(f'    targetextension "{lib.get("target_extension", ".exe")}"')
            self.premake_content.append('    ')

        target_name = lib.get('target_name')
        if target_name:
            self.premake_content.append(f'    targetname "{target_name}"')
        if 'target_prefix' in lib:
            self.premake_content.append(f'    targetprefix "{lib["target_prefix"]}"')
        if target_name or 'target_prefix' in lib:
            self.premake_content.append('    ')

        # Add source files
        if source_files:
            self.premake_content.append('    files {')
            for source in source_files:
                self.premake_content.append(f'        "{source}",')
            self.premake_content.append('    }')
            self.premake_content.append('    ')

        # Premake's gmake action does not create Objective-C++ rules for .mm
        # files. Platform shims use C++ wrapper TUs marked here so the normal
        # C++ object rule invokes clang in Objective-C++ mode on those files.
        objcxx_sources = lib.get('objcxx_source_files', [])
        for source in objcxx_sources:
            self.premake_content.extend([
                f'    filter "files:{source}"',
                '        buildoptions { "-x", "objective-c++" }',
                '    filter {}',
                '    '
            ])

        # Add source patterns
        if source_patterns:
            for pattern in source_patterns:
                self.premake_content.extend([
                    '    files {',
                    f'        "{pattern}",',
                    '    }',
                    '    '
                ])

        # add target exclusions plus platform exclusions. Library targets expand
        # their own source patterns here, so each platform filter must protect
        # them from platform-incompatible sources.
        exclude_patterns = list(lib.get('exclude_patterns', []))
        if self.use_linux_config:
            linux_config = self.config.get('platforms', {}).get('linux', {})
            exclude_patterns.extend(linux_config.get('exclude_source_files', []))
        elif self.use_windows_config:
            windows_config = self.config.get('platforms', {}).get('windows', {})
            exclude_patterns.extend(windows_config.get('exclude_source_files', []))
        if exclude_patterns:
            self.premake_content.extend([
                '    removefiles {',
            ])
            for exclude_pattern in exclude_patterns:
                self.premake_content.append(f'        "{exclude_pattern}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Profiling may opt diagnostic runtimes back in without shipping them.
        for configuration in ('release', 'release_profile'):
            release_exclude_patterns = lib.get(
                configuration + '_exclude_patterns', lib.get('release_exclude_patterns', []))
            if not release_exclude_patterns:
                continue
            self.premake_content.extend([
                f'    filter "configurations:{configuration}"',
                '        removefiles {',
            ])
            for release_exclude_pattern in release_exclude_patterns:
                self.premake_content.append(f'            "{release_exclude_pattern}",')
            self.premake_content.extend([
                '        }',
                '    filter {}',
                '    '
            ])


        # Add include directories
        all_includes = []

        # Add consolidated global and platform-specific includes
        consolidated_includes = self._get_consolidated_includes()
        all_includes.extend(consolidated_includes)

        # Add library-specific include if specified
        if 'include' in lib:
            all_includes.append(lib['include'])
        all_includes.extend(lib.get('includes', []))

        # Add other external library includes
        for lib_name in dependencies:
            if lib_name in self.external_libraries:
                include_path = self.external_libraries[lib_name]['include']
                if include_path:
                    all_includes.append(include_path)

        # Remove duplicates while preserving order
        seen = set()
        unique_includes = []
        for include in all_includes:
            if include and include not in seen:
                unique_includes.append(include)
                seen.add(include)

        if unique_includes:
            self.premake_content.extend([
                '    includedirs {',
            ])
            for include_path in unique_includes:
                self.premake_content.append(f'        "{include_path}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add build options
        base_compiler, _ = self._get_compiler_info()
        build_opts = self._get_build_options(base_compiler)
        # Static archives also provide host symbols to dynamically linked
        # runtime tests; hiding them prevents the executable from satisfying
        # the runtime DSO's intentionally deferred host imports.
        # Linux shared objects need PIC in their own objects; relying on the
        # final link step cannot repair text relocations in a validation DSO.
        if ((lib.get('pic') or (self.use_linux_config and lib.get('pic_linux')) or
             (link_type == 'dynamic' and self.use_linux_config))
                and '-fPIC' not in build_opts):
            build_opts.append('-fPIC')

        # Check if this project has mixed C/C++ files
        c_files_present = any(f.endswith('.c') for f in source_files) or any(
            '*.c' in pattern for pattern in source_patterns)
        cpp_files_present = any(f.endswith('.cpp') for f in source_files) or any(
            '*.cpp' in pattern for pattern in source_patterns)

        if c_files_present and cpp_files_present and final_language == "C++":
            # Mixed project: use file-specific build options
            c_build_opts = build_opts + ['-std=c17']  # Default C standard for mixed projects
            cpp_standard = self._get_cpp_standard(lib)
            cpp_build_opts = build_opts + [f'-std={cpp_standard}']

            # C file build options
            self.premake_content.extend([
                '    filter "files:**.c"',
                '        buildoptions {',
            ])
            for opt in c_build_opts:
                self.premake_content.append(f'            "{opt}",')
            self.premake_content.extend([
                '        }',
                '    ',
                '    filter "files:**.cpp"',
                '        buildoptions {',
            ])
            for opt in cpp_build_opts:
                self.premake_content.append(f'            "{opt}",')
            self.premake_content.extend([
                '        }',
                '    ',
                '    filter {}',
                '    '
            ])
        else:
            # Pure language project: use global build options
            if final_language == "C++":
                cpp_standard = self._get_cpp_standard(lib)
                build_opts.append(f'-std={cpp_standard}')
            elif final_language == "C":
                # Add C standard support - use the corrected standard for split projects
                if project_name.endswith('-c'):
                    # Use the corrected C standard for split C projects
                    build_opts.append(f'-std={standard}')
                else:
                    # For regular C projects, get from library config
                    _, c_standard, _ = self._get_language_info(lib)
                    build_opts.append(f'-std={c_standard}')

            # Add Windows DLL export flags for lambda-data projects - moved to linkoptions
            # if (self.use_windows_config and link_type == 'dynamic' and
            #     project_name.startswith('lambda-data')):
            #     build_opts.extend(['-Wl,--export-all-symbols', '-Wl,--enable-auto-import'])

            self.premake_content.extend([
                '    buildoptions {',
            ])
            for i, opt in enumerate(build_opts):
                comma = ',' if i < len(build_opts) - 1 else ''
                self.premake_content.append(f'        "{opt}"{comma}')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add library dependencies
        if dependencies:
            executable_external_deps = []
            if link_type == 'executable' or lib.get('validation_source_target'):
                executable_external_deps = self._executable_external_dependencies(lib)
            # Separate internal and external dependencies
            internal_deps = []
            external_deps = []
            configured_targets = {
                target.get('name'): target for target in self.config.get('targets', [])
                if target.get('name')
            }
            for dep in dependencies:
                if dep in self.external_libraries:
                    external_deps.append(dep)
                else:
                    target = configured_targets.get(dep)
                    if target:
                        target_sources = target.get('source_files', []) or target.get('sources', [])
                        target_patterns = target.get('source_patterns', [])
                        has_c = any(path.endswith('.c') for path in target_sources) or any(
                            '*.c' in pattern for pattern in target_patterns)
                        has_cpp = any(path.endswith('.cpp') for path in target_sources) or any(
                            '*.cpp' in pattern for pattern in target_patterns)
                        # Mixed targets have an empty wrapper archive; final
                        # consumers must link the concrete mixed-language
                        # project or none of its object files are reachable.
                        internal_deps.append(f'{dep}-cpp' if has_c and has_cpp else dep)
                    else:
                        internal_deps.append(dep)

            # A static archive cannot propagate its own requirements.  Final
            # executables must link the transitive external closure after the
            # internal archive list; otherwise ld sees providers too early and
            # reports their symbols as unresolved.
            if executable_external_deps:
                external_deps = executable_external_deps

            # Process special_flags for frameworks
            special_flags_frameworks = []
            special_flags = lib.get('special_flags', '')
            if special_flags:
                # Parse special_flags to extract frameworks
                flag_parts = special_flags.split()
                i = 0
                while i < len(flag_parts):
                    if flag_parts[i] == '-framework' and i + 1 < len(flag_parts):
                        framework_name = flag_parts[i + 1]
                        special_flags_frameworks.append(framework_name)
                        i += 2
                    else:
                        i += 1

            # Add libdirs if we have dependencies
            self.premake_content.extend([
                '    libdirs {',
            ])

            # Add platform-specific library paths
            if link_type == 'executable':
                # Final executables add configured external directories below.
                # Do not put /usr/local ahead of them: on Apple Silicon it can
                # select an x86_64 dylib instead of the configured ARM archive.
                self.premake_content.append('        "build/lib",')
            elif self.use_windows_config:
                self.premake_content.extend([
                    '        "/clang64/lib",',
                    '        "win-native-deps/lib",',
                    '        "build/lib",',
                ])
            else:
                self.premake_content.extend([
                    '        "/opt/homebrew/lib",',
                    '        "/usr/local/lib",',
                    '        "build/lib",',
                ])

            self.premake_content.extend([
                '    }',
                '    '
            ])

            # Add linkoptions for external static libraries
            if external_deps:
                static_libs = []
                frameworks = []
                dynamic_libs = []
                for dep in external_deps:
                    if dep in self.external_libraries:
                        lib_info = self._external_library_for_target(lib, dep)

                        # Skip libraries with link type "none"
                        if lib_info.get('link') == 'none':
                            continue

                        lib_path = lib_info['lib']

                        if lib_info.get('link') == 'dynamic':
                            if lib_path.startswith('-framework '):
                                frameworks.append(lib_path.replace('-framework ', ''))
                            elif lib_path.startswith('-l'):
                                dynamic_libs.append(lib_path.replace('-l', ''))
                            else:
                                dynamic_libs.append(lib_path)
                        else:
                            # Premake rewrites links relative to build/premake.
                            # Executable links must retain the config-relative
                            # path so its generated -L directory lands at the
                            # repository root; archive linkoptions retain the
                            # historical spelling for compatibility.
                            if (link_type != 'executable' and
                                    not lib_path.startswith('/') and
                                    not lib_path.startswith('-l')):
                                lib_path = f"../../{lib_path}"
                            static_libs.append(lib_path)

                # Static libraries on a final executable must be emitted in
                # links, after internal archive dependencies. Premake places
                # linkoptions before LIBS on gmake, which breaks one-pass
                # archive resolution for the Lambda module graph.
                if static_libs:
                    if link_type == 'executable' and self.use_macos_config:
                        # Force-load the configured archive instead of a bare
                        # -l name: ld otherwise prefers a same-named dylib,
                        # leaving lambda-static with accidental local runtime
                        # dependencies and incompatible provider ABIs.
                        self.premake_content.append('    linkoptions {')
                        for static_lib in static_libs:
                            mac_static_lib = static_lib
                            if not mac_static_lib.startswith('/'):
                                mac_static_lib = f'../../{mac_static_lib}'
                            self.premake_content.append(
                                f'        "-Wl,-force_load,{mac_static_lib}",')
                        self.premake_content.extend([
                            '    }',
                            '    '
                        ])
                    elif link_type == 'executable':
                        static_link_dirs = []
                        static_link_names = []
                        for static_lib in static_libs:
                            if static_lib.startswith('-l'):
                                static_link_names.append(static_lib[2:])
                                continue
                            directory, filename = os.path.split(static_lib)
                            if directory and directory not in static_link_dirs:
                                static_link_dirs.append(directory)
                            name, extension = os.path.splitext(filename)
                            if extension == '.a' and name.startswith('lib'):
                                name = name[3:]
                            # macOS still needs a late -l entry: omitting it
                            # leaves static runtime providers unresolved after
                            # the concrete module archives are linked.
                            static_link_names.append(
                                name if self.use_macos_config else f'{name}:static')
                        if static_link_dirs:
                            self.premake_content.append('    libdirs {')
                            # Project-local archives must win over package-manager
                            # directories: Homebrew can provide ABI-incompatible
                            # RE2/ThorVG variants with the same -l names.
                            ordered_static_dirs = sorted(
                                static_link_dirs,
                                key=lambda directory: directory.startswith('/opt/') or
                                directory.startswith('/usr/'))
                            for directory in ordered_static_dirs:
                                self.premake_content.append(f'        "{directory}",')
                            self.premake_content.extend([
                                '    }',
                                '    '
                            ])
                    else:
                        self.premake_content.append('    linkoptions {')
                        for lib_path in static_libs:
                            self.premake_content.append(f'        "{lib_path}",')
                        # Add Windows system libraries that static libraries depend on
                        if self.use_windows_config:
                            # Windows networking libraries for CURL
                            self.premake_content.extend([
                                '        "-lws2_32",',
                                '        "-lwsock32",',
                                '        "-lwinmm",',
                                '        "-lcrypt32",',
                                '        "-lbcrypt",',
                                '        "-ladvapi32",',
                            ])
                        # Add Windows DLL export flags for lambda-data projects
                        if (self.use_windows_config and link_type == 'dynamic' and project_name.startswith('lambda-data')):
                            self.premake_content.extend([
                                '        "-Wl,--export-all-symbols",',
                                '        "-Wl,--enable-auto-import",',
                            ])
                        self.premake_content.extend([
                            '    }',
                            '    '
                        ])

                # Add frameworks, dynamic libraries, and internal libraries to links
                if frameworks or dynamic_libs or internal_deps or special_flags_frameworks or \
                        (link_type == 'executable' and static_libs and not self.use_macos_config):
                    self.premake_content.append('    links {')
                    # Add frameworks from external dependencies (macOS only)
                    if not self.use_windows_config:
                        for framework in frameworks:
                            self.premake_content.append(f'        "{framework}.framework",')
                    # Add frameworks from special_flags (macOS only)
                    if not self.use_windows_config:
                        for framework in special_flags_frameworks:
                            self.premake_content.append(f'        "{framework}.framework",')
                    for dyn_lib in dynamic_libs:
                        self.premake_content.append(f'        "{dyn_lib}",')
                    if not (self.use_linux_config and link_type == 'executable'):
                        for dep in internal_deps:
                            self.premake_content.append(f'        "{dep}",')
                    if link_type == 'executable' and not self.use_macos_config:
                        for static_link_name in static_link_names:
                            self.premake_content.append(f'        "{static_link_name}",')
                    self.premake_content.extend([
                        '    }',
                        '    '
                    ])
            else:
                # Add links for internal libraries and special_flags frameworks only
                if internal_deps or special_flags_frameworks:
                    self.premake_content.append('    links {')
                    # Add frameworks from special_flags (macOS only)
                    if not self.use_windows_config:
                        for framework in special_flags_frameworks:
                            self.premake_content.append(f'        "{framework}.framework",')
                    for dep in internal_deps:
                        self.premake_content.append(f'        "{dep}",')
                    self.premake_content.extend([
                        '    }',
                        '    '
                    ])

            if self.use_linux_config and link_type == 'executable' and internal_deps:
                # Internal archives are linked through the explicit GNU group
                # below; retain project ordering so Premake still builds them
                # before the executable.
                self.premake_content.extend([
                    '    dependson {',
                ])
                for dep in internal_deps:
                    target_name = dep[:-4] if dep.endswith('-cpp') else dep
                    if not configured_targets.get(target_name, {}).get('build_owner'):
                        self.premake_content.append(f'        "{dep}",')
                self.premake_content.extend([
                    '    }',
                    '    '
                ])

            if self.use_linux_config and link_type == 'executable':
                # GNU ld scans an archive once unless it is in a group. Lambda's
                # active runtime and Radiant provide symbols to each other, so
                # the complete static internal closure must be rescanned.
                linux_group_archives = []
                linux_dynamic_libraries = []
                linux_dynamic_rpaths = []
                for dep in internal_deps:
                    target_name = dep[:-4] if dep.endswith('-cpp') else dep
                    target = configured_targets.get(target_name, {})
                    if target.get('link', 'static') != 'dynamic':
                        linux_group_archives.append(self._internal_static_archive(dep))
                        continue
                    target_dir = target.get('target_dir', 'build/lib').rstrip('/')
                    target_prefix = target.get('target_prefix', 'lib')
                    target_output = target.get('target_name', target_name)
                    dynamic_suffix = '.so'
                    dynamic_filename = f'{target_prefix}{target_output}{dynamic_suffix}'
                    if os.path.isabs(target_dir):
                        dynamic_path = f'{target_dir}/{dynamic_filename}'
                    elif target_dir == 'build/lib':
                        dynamic_path = f'../lib/{dynamic_filename}'
                    else:
                        dynamic_path = f'../../{target_dir}/{dynamic_filename}'
                    linux_dynamic_libraries.append(dynamic_path)
                    project_dir = lib.get('target_dir', '.') or '.'
                    if not os.path.isabs(target_dir):
                        runtime_dir = os.path.relpath(target_dir, start=project_dir)
                        if runtime_dir not in linux_dynamic_rpaths:
                            linux_dynamic_rpaths.append(runtime_dir)
                if len(linux_group_archives) > 1:
                    # Keep the complete group in one linker option. Premake
                    # drops archive arguments that duplicate project links
                    # when they are supplied as separate linkoptions.
                    group_option = '-Wl,--start-group,' + ','.join(
                        linux_group_archives) + ',--end-group'
                    self.premake_content.extend([
                        '    linkoptions {',
                        f'        "{group_option}",',
                    ])
                    self.premake_content.extend([
                        '    }',
                        '    '
                    ])
                if linux_dynamic_libraries:
                    self.premake_content.extend([
                        '    linkoptions {',
                    ])
                    for dynamic_library in linux_dynamic_libraries:
                        self.premake_content.append(f'        "{dynamic_library}",')
                    for runtime_dir in linux_dynamic_rpaths:
                        self.premake_content.append(
                            '        "-Wl,-rpath,\'$$ORIGIN/' + runtime_dir + '\'",')
                    self.premake_content.extend([
                        '    }',
                        '    '
                    ])

        # Add Windows DLL export flags for lambda-data projects as separate linkoptions
        if (self.use_windows_config and link_type == 'dynamic' and
            project_name.startswith('lambda-data')):
            if project_name == 'lambda-data-cpp':
                # Use .def file for C++ project for precise symbol export
                self.premake_content.extend([
                    '    linkoptions {',
                    '        "-Wl,--output-def,lambda-data-cpp.def",',
                    '        "../../lambda-data-cpp.def",',
                    '    }',
                    '    '
                ])
            else:
                # Use export-all-symbols for C project
                self.premake_content.extend([
                    '    linkoptions {',
                    '        "-Wl,--export-all-symbols",',
                    '        "-Wl,--enable-auto-import",',
                    '    }',
                    '    '
                ])

        # A hosted native module intentionally resolves its host services when
        # the trusted host loads it. Platform linkers use different spellings
        # for that normal shared-module contract.
        link_options = lib.get('link_options', [])
        platform_key = 'link_options_windows' if self.use_windows_config else \
            ('link_options_macos' if self.use_macos_config else 'link_options_linux')
        link_options = link_options + lib.get(platform_key, [])
        if link_options:
            self.premake_content.append('    linkoptions {')
            for option in link_options:
                self.premake_content.append(f'        "{option}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # The archive-linked host exposes the same Jube ABI as the main host.
        if project_name == 'lambda-exe':
            self.premake_content.extend(self._host_export_link_options())
            self._emit_host_sanitizer_options()

        # Add platform-specific defines
        platform_defines = []
        if self.use_windows_config:
            # Add Windows-specific defines for static linking
            platforms_config = self.config.get('platforms', {})
            windows_config = platforms_config.get('windows', {})
            windows_flags = windows_config.get('flags', [])

            # Extract define flags from Windows flags
            for flag in windows_flags:
                if flag.startswith('D'):
                    platform_defines.append(flag[1:])  # Remove 'D' prefix

            # Add critical static linking defines for Windows
            platform_defines.extend(['UTF8PROC_STATIC', 'CURL_STATICLIB'])
        elif self.use_linux_config:
            # library projects do not inherit the workspace-level Linux filter;
            # keep POSIX feature declarations consistent with the main binary.
            platform_defines.extend(['LINUX', '_GNU_SOURCE', 'NATIVE_LINUX_BUILD'])

        # Add target-specific defines
        target_defines = lib.get('defines', []) if isinstance(lib, dict) else []
        all_defines = platform_defines + target_defines

        if all_defines:
            self.premake_content.extend([
                '    defines {',
            ])
            for define in all_defines:
                self.premake_content.append(f'        "{define}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        if lib.get('optimize'):
            self.premake_content.append(f'    optimize "{lib["optimize"]}"')
        self._emit_file_rules(lib.get("file_rules", []))
        self._emit_library_build_dependencies(self._executable_external_dependencies(lib))

        # Add macOS frameworks for library projects
        if self.use_macos_config and lib.get('macos_frameworks', None) != []:
            self.premake_content.extend([
                '    -- Add macOS frameworks',
                '    linkoptions {'
            ])

            # Add macOS frameworks using linkoptions
            for lib_name in self.external_libraries:
                if self.external_libraries[lib_name].get('link') == 'dynamic':
                    lib_flag = self.external_libraries[lib_name]['lib']
                    if lib_flag.startswith('-framework '):
                        allowed = lib.get('macos_frameworks')
                        if allowed is None or lib_flag[len('-framework '):] in allowed:
                            self.premake_content.append(f'        "{lib_flag}",')

            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Automatically add C++ standard library for C++ library projects
        if needs_cpp_stdlib and not self.use_windows_config:
            # Add C++ standard library based on platform
            cpp_stdlib = 'c++' if self.use_macos_config else 'stdc++'
            self.premake_content.extend([
                '    -- Automatically added C++ standard library',
                '    links {',
                f'        "{cpp_stdlib}",',
                '    }',
                '    '
            ])

        self.premake_content.append('')

    def _create_wrapper_project(self, lib_name: str, sub_projects: List[str], lib: Dict[str, Any] = None) -> None:
        """Create a wrapper project that combines multiple sub-projects"""
        # Determine library type based on link attribute
        link_type = lib.get('link', 'static') if lib else 'static'

        # Force DLL for lambda-data on Windows to avoid static library dependency issues
        # if self.use_windows_config and lib_name.startswith('lambda-data'):
        #     link_type = 'dynamic'

        kind = "SharedLib" if link_type == 'dynamic' else "StaticLib"

        self.premake_content.extend([
            f'project "{lib_name}"',
            f'    kind "{kind}"',
            '    language "C++"',
            f'    targetdir "{lib.get("target_dir", "build/lib") if lib else "build/lib"}"',
            '    objdir "build/obj/%{prj.name}"',
            '    ',
            *self._static_lib_rebuild_lines(kind),
            '    -- Wrapper library with empty source file',
            '    files {',
            '        "utils/empty.cpp",',
            '    }',
            '    ',
            '    links {',
        ])
        for source in sub_projects:
            self.premake_content.append(f'        "{source}",')
        self.premake_content.extend([
            '    }',
            '    '
        ])
        self.premake_content.append('')

    def _generate_meta_library(self, lib: Dict[str, Any]) -> None:
        """Generate a meta-library that combines other libraries"""
        lib_name = lib['name']
        dependencies = lib.get('libraries', [])
        sources = lib.get('sources', [])

        # Determine library type based on link attribute
        link_type = lib.get('link', 'static')
        kind = "SharedLib" if link_type == 'dynamic' else "StaticLib"

        self.premake_content.extend([
            f'project "{lib_name}"',
            f'    kind "{kind}"',
            '    language "C"',
            '    targetdir "build/lib"',
            '    objdir "build/obj/%{prj.name}"',
            '    ',
            *self._static_lib_rebuild_lines(kind),
            '    -- Meta-library: combines source files from dependencies',
            '    files {',
        ])

        # Add sources directly specified in the library
        for source in sources:
            self.premake_content.append(f'        "{source}",')

        # Add source files from dependent inline libraries
        inline_libs = ['strbuf', 'strview', 'mem-pool', 'datetime', 'string', 'url']
        for dep in dependencies:
            if dep in inline_libs:
                # Find the actual library definition to get its sources
                for config_lib in self.config.get('libraries', []):
                    if config_lib.get('name') == dep and 'sources' in config_lib:
                        for source in config_lib['sources']:
                            self.premake_content.append(f'        "{source}",')

        self.premake_content.extend([
            '    }',
            '    ',
        ])

        # Add include directories - start with consolidated includes
        all_includes = []

        # Add consolidated global and platform-specific includes
        consolidated_includes = self._get_consolidated_includes()
        all_includes.extend(consolidated_includes)

        # Add default lib/mem-pool/include for meta-libraries
        all_includes.append(str(sibling_roots()[0] / "lib/mem-pool/include"))

        # Add external library include paths for meta-library dependencies
        inline_libs = ['strbuf', 'strview', 'mem-pool', 'datetime', 'string', 'url']
        external_deps = [dep for dep in dependencies if dep not in inline_libs]
        for lib_name in external_deps:
            if lib_name in self.external_libraries:
                include_path = self.external_libraries[lib_name]['include']
                if include_path:
                    all_includes.append(include_path)

        # Remove duplicates while preserving order
        seen = set()
        unique_includes = []
        for include in all_includes:
            if include and include not in seen:
                unique_includes.append(include)
                seen.add(include)

        if unique_includes:
            self.premake_content.extend([
                '    includedirs {',
            ])
            for include_path in unique_includes:
                self.premake_content.append(f'        "{include_path}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add library dependencies for meta-libraries
        if dependencies:
            external_deps = [dep for dep in dependencies if dep not in inline_libs]
            if external_deps:
                self.premake_content.extend([
                    '    libdirs {',
                ])

                # Add platform-specific library paths
                if self.use_windows_config:
                    self.premake_content.extend([
                        '        "/clang64/lib",',
                        '        "win-native-deps/lib",',
                    ])
                else:
                    self.premake_content.extend([
                        '        "/opt/homebrew/lib",',
                        '        "/usr/local/lib",',
                    ])

                self.premake_content.extend([
                    '    }',
                    '    ',
                ])

                # For SharedLib (link: dynamic) we must resolve external symbols
                # at link time — that means feeding the actual .a/.dylib paths to
                # the linker rather than `-l<name>`, because deps like
                # `build_temp/utf8proc/build/...`
                # don't live in any standard libdir. For static archives, the
                # plain `links { "<name>" }` form is fine: symbols get deferred
                # to the final exe link, where lambda-data or the test
                # entry provides the resolved paths.
                if link_type == 'dynamic':
                    self.premake_content.append('    linkoptions {')
                    for dep in external_deps:
                        if dep in self.external_libraries:
                            lib_path = self.external_libraries[dep].get('lib', '')
                            if lib_path:
                                # Premake gmake files live in build/premake/,
                                # so prefix relative paths to climb back to repo root.
                                if not lib_path.startswith('/'):
                                    lib_path = f'../../{lib_path}'
                                self.premake_content.append(f'        "{lib_path}",')
                            else:
                                # External lib has no `lib` field (e.g. system
                                # framework). Fall back to -l form.
                                self.premake_content.append(f'        "-l{dep}",')
                        else:
                            self.premake_content.append(f'        "-l{dep}",')
                    self.premake_content.extend([
                        '    }',
                        '    '
                    ])
                else:
                    self.premake_content.append('    links {')
                    for dep in external_deps:
                        self.premake_content.append(f'        "{dep}",')
                    self.premake_content.extend([
                        '    }',
                        '    '
                    ])

        # Get compiler-specific build options
        base_compiler, _ = self._get_compiler_info()
        build_opts = self._get_build_options(base_compiler)
        if lib.get('pic') and '-fPIC' not in build_opts:
            build_opts.append('-fPIC')

        # Filter out C++ standard flags since this is a C-only meta-library
        build_opts = [opt for opt in build_opts if not opt.startswith('-std=c++')]

        self.premake_content.extend([
            '    buildoptions {',
        ])

        for opt in build_opts:
            self.premake_content.append(f'        "{opt}",')

        self.premake_content.extend([
            '    }',
            '    '
        ])

        # Add defines from target configuration
        target_defines = lib.get('defines', [])
        if target_defines:
            self.premake_content.extend([
                '    defines {',
            ])
            for define in target_defines:
                self.premake_content.append(f'        "{define}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add Windows DLL export flags for lambda-data projects as separate linkoptions
        if (self.use_windows_config and lib.get('link') == 'dynamic' and
            lib_name.startswith('lambda-data')):
            # Curl's transitive static dependencies (not listed separately in dependencies[])
            curl_static_deps = [
                '/clang64/lib/libiconv.a',
                '/clang64/lib/libzstd.a',
                '-lsecur32',
                '-limm32',
                '-ldbghelp',
                '-luserenv',
            ]
            if lib_name == 'lambda-data-cpp':
                # Use .def file for C++ project for precise symbol export
                link_opts = ['    linkoptions {']
                link_opts.extend(f'        "{dep}",' for dep in curl_static_deps)
                link_opts += [
                    '        "-Wl,--output-def,lambda-data-cpp.def",',
                    '        "../../lambda-data-cpp.def",',
                    '    }',
                    '    '
                ]
                self.premake_content.extend(link_opts)
            else:
                # Use export-all-symbols for C project
                link_opts = ['    linkoptions {']
                link_opts.extend(f'        "{dep}",' for dep in curl_static_deps)
                link_opts += [
                    '        "-Wl,--export-all-symbols",',
                    '        "-Wl,--enable-auto-import",',
                    '    }',
                    '    '
                ]
                self.premake_content.extend(link_opts)


        self.premake_content.append('')

    def generate_test_projects(self) -> None:
        """Generate test executable projects from test suites or test_projects"""
        # Handle new test_projects format (for cross-platform builds)
        test_projects = self.config.get('test_projects', [])
        if test_projects:
            for test_project in test_projects:
                self._generate_test_project(test_project)
            return

        # Handle old test configuration format (backward compatibility)
        test_config = self.config.get('test', {})
        if not test_config:
            # No test configuration, skip test generation
            return

        test_suites = test_config.get('test_suites', [])

        for suite in test_suites:
            suite_name = suite.get('suite', '')
            suite_type = suite.get('type', '')

            # Skip disabled test suites
            if suite.get('disabled', False):
                vlog(f"Skipping disabled test suite: {suite_name}")
                continue

            # Determine test framework type for this suite
            is_criterion_suite = False

            if suite_type == 'library':
                is_criterion_suite = True
            else:
                # Assume it's Criterion/library tests
                is_criterion_suite = True

            # Skip problematic test suites that have linking issues in the old test system
            # Note: All test suites now enabled with proper dependencies
            problematic_suites = []  # All test suites now enabled
            if suite_name in problematic_suites:
                continue

            self._generate_test_suite(suite)

    def _generate_test_project(self, project: Dict[str, Any]) -> None:
        """Generate a single test project from test_projects configuration"""
        name = project.get('name', '')
        kind = project.get('kind', 'ConsoleApp')
        language = project.get('language', 'C')
        files = project.get('files', [])
        links = project.get('links', [])

        if not name or not files:
            return

        self.premake_content.extend([
            '',
            f'project "{name}"',
            f'    kind "{kind}"',
            f'    language "{language}"',
            f'    targetdir "{self.config.get("target_dir", "test")}"',
            f'    objdir "build/obj/%{{prj.name}}"',
            f'    targetextension ".exe"',
            '    filter "configurations:coverage"',
            f'        targetdir "{self.coverage_bin_dir}"',
            '    filter {}',
            '',
            f'    files {{',
        ])

        # Add source files
        for file in files:
            self.premake_content.append(f'        "{file}",')

        self.premake_content.extend([
            '    }',
            '',
        ])

        # Add include directories using consolidated includes
        all_includes = []

        # Add consolidated global and platform-specific includes
        consolidated_includes = self._get_consolidated_includes()
        all_includes.extend(consolidated_includes)

        # Add legacy include_dirs
        include_dirs = self.config.get('include_dirs', [])
        all_includes.extend(include_dirs)

        # Remove duplicates while preserving order
        seen = set()
        unique_includes = []
        for include in all_includes:
            if include and include not in seen:
                unique_includes.append(include)
                seen.add(include)

        if unique_includes:
            self.premake_content.append('    includedirs {')
            for include_dir in unique_includes:
                self.premake_content.append(f'        "{include_dir}",')
            self.premake_content.extend([
                '    }',
                '',
            ])

        self.premake_content.extend([
            '    libdirs {'
        ])

        # Add library directories
        for lib_dir in self.config.get('lib_dirs', []):
            self.premake_content.append(f'        "{lib_dir}",')

        self.premake_content.extend([
            '    }',
            '',
            '    links {'
        ])

        # Add linked libraries
        for link in links:
            self.premake_content.append(f'        "{link}",')

        for lib in self.config.get('libraries', []):
            self.premake_content.append(f'        "{lib}",')

        self.premake_content.extend([
            '    }',
            '',
        ])

        # Add build options
        cflags = self.config.get('cflags', [])
        cxxflags = self.config.get('cxxflags', [])

        if cflags:
            self.premake_content.extend([
                '    filter "files:**.c"',
                '        buildoptions {'
            ])
            for flag in cflags:
                self.premake_content.append(f'            "{flag}",')
            self.premake_content.extend([
                '        }',
                ''
            ])

        if cxxflags:
            self.premake_content.extend([
                '    filter "files:**.cpp"',
                '        buildoptions {'
            ])
            for flag in cxxflags:
                self.premake_content.append(f'            "{flag}",')
            self.premake_content.extend([
                '        }',
                ''
            ])

        # Add defines
        defines = self.config.get('defines', [])
        if defines:
            self.premake_content.extend([
                '    defines {'
            ])
            for define in defines:
                self.premake_content.append(f'        "{define}",')
            self.premake_content.extend([
                '    }',
                ''
            ])

        # Add platform-specific settings
        platform = self.config.get('platform', '')
        if platform == 'Linux_x64':
            self.premake_content.extend([
                f'    filter "platforms:{platform}"',
                '        system "linux"',
                '        architecture "x64"',
                '        toolset "gcc"',
                '        gccprefix "x86_64-linux-gnu-"',
                ''
            ])

        self.premake_content.extend([
            '    filter {}',
            ''
        ])

    def _generate_test_suite(self, suite: Dict[str, Any]) -> None:
        """Generate test projects for a specific test suite"""
        suite_name = suite.get('suite', '')
        special_flags = suite.get('special_flags', '')
        cpp_flags = suite.get('cpp_flags', '')

        # Handle both old and new configuration formats
        if 'tests' in suite:
            # New format: tests array with individual test objects
            tests = suite.get('tests', [])
            for test in tests:
                # Skip tests marked with "skip": true or "disabled": true
                if test.get('skip', False) or test.get('disabled', False):
                    test_name = test.get('name', test.get('source', 'unknown'))
                    vlog(f"Skipping test: {test_name}")
                    continue
                # Runner-only entries reuse a compiled executable with a focused
                # argument set, so they must not emit a duplicate Premake project.
                if test.get('runner_only', False):
                    vlog(f"Skipping runner-only test entry: {test.get('name', 'unknown')}")
                    continue

                source = test.get('source', '')
                binary_name = test.get('binary', '').replace('.exe', '')
                dependencies = test.get('dependencies', [])
                libraries = test.get('libraries', [])
                defines = test.get('defines', [])
                test_name_override = test.get('name', '')

                # Check for gtest flag and add gtest libraries
                if test.get('gtest', False):
                    # Add gtest and gtest_main to libraries if not already present
                    if 'gtest' not in libraries:
                        libraries.append('gtest')
                    if 'gtest_main' not in libraries:
                        libraries.append('gtest_main')

                # Enhanced support for test-specific flags and additional sources
                test_special_flags = test.get('special_flags', special_flags)  # Test-specific flags override suite flags
                additional_sources = test.get('additional_sources', [])  # New field for extra source files
                if 'lambda-runtime-full' in dependencies:
                    # The hosted validator DSO resolves these core globals from
                    # its executable host.  Compile a concrete reference into
                    # every host so archive extraction cannot omit either one.
                    additional_sources = additional_sources + [
                        'test/lib/runtime_full_host_symbols.cpp'
                    ]

                # Apply platform-specific overrides for tests
                if self.use_macos_config:
                    macos_overrides = test.get('macos', {})
                    if macos_overrides:
                        # Override additional_sources if specified
                        if 'additional_sources' in macos_overrides:
                            additional_sources = macos_overrides['additional_sources']
                        # Add extra libraries
                        if 'libraries' in macos_overrides:
                            libraries = libraries + [lib for lib in macos_overrides['libraries'] if lib not in libraries]
                        # Remove libraries not available on macOS
                        if 'exclude_libraries' in macos_overrides:
                            exclude_set = set(macos_overrides['exclude_libraries'])
                            libraries = [lib for lib in libraries if lib not in exclude_set]

                if self.use_windows_config:
                    windows_overrides = test.get('windows', {})
                    if windows_overrides:
                        if 'libraries' in windows_overrides:
                            libraries = libraries + [lib for lib in windows_overrides['libraries'] if lib not in libraries]
                        if 'exclude_libraries' in windows_overrides:
                            exclude_set = set(windows_overrides['exclude_libraries'])
                            libraries = [lib for lib in libraries if lib not in exclude_set]

                if self.use_linux_config:
                    linux_overrides = test.get('linux', {})
                    if linux_overrides:
                        if 'libraries' in linux_overrides:
                            libraries = libraries + [lib for lib in linux_overrides['libraries'] if lib not in libraries]
                        if 'exclude_libraries' in linux_overrides:
                            exclude_set = set(linux_overrides['exclude_libraries'])
                            libraries = [lib for lib in libraries if lib not in exclude_set]

                if not source or not binary_name:
                    continue

                # Avoid subdirectory structure by flattening test names
                # Extract just the filename from binary path to prevent double prefixes
                import os
                binary_basename = os.path.basename(binary_name)
                test_name = binary_basename.replace('/', '_')
                if test_name.startswith('test_'):
                    test_name = test_name[5:]  # Remove 'test_' prefix only
                test_name = f"test_{test_name}"
                additional_files = test.get('additional_files', [])

                # Determine correct file path - use relative paths from project root
                # Owner paths may resolve inside the workspace (for example under temp/).
                if source.startswith(("test/", "../")) or os.path.isabs(source) or os.path.isfile(source):
                    test_file_path = source
                else:
                    test_file_path = f"test/{source}"

                # Ensure path exists before adding to project
                full_path = os.path.join(os.getcwd(), test_file_path)
                if not os.path.exists(full_path):
                    elog(f"Warning: Test file not found: {test_file_path}")
                    continue

                test_disable_sanitizer = test.get('disable_sanitizer', False)
                self._generate_single_test(test_name, test_file_path, dependencies, test_special_flags, cpp_flags, libraries, defines, additional_files, additional_sources, binary_name, test_disable_sanitizer)

    def _generate_single_test(self, test_name: str, test_file_path: str, dependencies: List[str],
                             special_flags: str, cpp_flags: str, libraries: List[str] = None, defines: List[str] = None, additional_files: List[str] = None, additional_sources: List[str] = None, target_name: str = None, disable_sanitizer_override: bool = False) -> None:
        """Generate a single test project"""
        if libraries is None:
            libraries = []
        if defines is None:
            defines = []
        if additional_files is None:
            additional_files = []
        if additional_sources is None:
            additional_sources = []

        source = test_file_path
        language = "C" if source.endswith('.c') else "C++"

        self.premake_content.extend([
            f'project "{test_name}"',
            '    kind "ConsoleApp"',
            f'    language "{language}"',
            '    targetdir "test"',
            '    objdir "build/obj/%{prj.name}"',
            '    filter "configurations:coverage"',
            f'        targetdir "{self.coverage_bin_dir}"',
            '    filter {}',
        ])

        # Use custom target name if provided, otherwise use the project name
        if target_name:
            # Remove .exe extension and extract just the filename for targetname
            clean_target_name = os.path.basename(target_name).replace('.exe', '')
            self.premake_content.append(f'    targetname "{clean_target_name}"')

        self.premake_content.extend([
            '    targetextension ".exe"',
            '    ',
            '    files {',
            f'        "{test_file_path}",',
        ])

        # Add additional source files if specified (NEW FEATURE)
        for additional_source in additional_sources:
            self.premake_content.append(f'        "{additional_source}",')

        # Add additional files if specified
        for additional_file in additional_files:
            self.premake_content.append(f'        "{additional_file}",')

        self.premake_content.extend([
            '    }',
            '    '
        ])

        # Add include directories using consolidated includes and parsed library definitions
        all_includes = []

        # Add consolidated global and platform-specific includes first
        consolidated_includes = self._get_consolidated_includes()
        all_includes.extend(consolidated_includes)

        # Add default mem-pool include for tests
        all_includes.append(str(sibling_roots()[0] / "lib/mem-pool/include"))

        # Add external library include paths from parsed definitions
        for lib_name, lib_info in self.external_libraries.items():
            if lib_name.startswith('tree-sitter') and lib_name not in libraries:
                continue
            # Skip libraries with link type "none"
            if lib_info.get('link') == 'none':
                continue

            if lib_info['include']:
                all_includes.append(lib_info['include'])

        # Add platform-specific include paths
        platform = self.config.get('platform', 'macOS')
        if platform == 'Linux_x64':
            # Linux cross-compilation paths
            all_includes.extend([
                "linux-deps/include",
                "linux-deps/include/ncurses",
            ])
        elif self.use_windows_config:
            # Windows/MSYS2 paths
            all_includes.extend([
                "/clang64/include",
                "win-native-deps/include",
            ])
        else:
            # macOS paths (default)
            # IMPORTANT: /opt/homebrew/include must come before /usr/local/include
            # to ensure Homebrew's gtest headers are found before any system-wide
            # gtest installation that may have incompatible declarations
            all_includes.extend([
                "/opt/homebrew/include",
                "/usr/local/include",
            ])

        # Remove duplicates while preserving order
        seen = set()
        unique_includes = []
        for include in all_includes:
            if include and include not in seen:
                unique_includes.append(include)
                seen.add(include)

        if unique_includes:
            self.premake_content.extend([
                '    includedirs {',
            ])
            for include_path in unique_includes:
                self.premake_content.append(f'        "{include_path}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add defines if specified
        project_defines = list(defines)
        if self.use_linux_config:
            # test targets compile shared C helpers too; keep glibc feature
            # declarations enabled just as they are for the main Linux target.
            for define in ['LINUX', '_GNU_SOURCE', 'NATIVE_LINUX_BUILD']:
                if define not in project_defines:
                    project_defines.append(define)
        if project_defines:
            self.premake_content.append('    defines {')
            for define in project_defines:
                self.premake_content.append(f'        "{define}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add library paths
        self.premake_content.append('    libdirs {')

        # Add platform-specific library paths
        platform = self.config.get('platform', 'macOS')
        if platform == 'Linux_x64':
            # Linux cross-compilation paths
            self.premake_content.extend([
                '        "linux-deps/lib",',
                '        "build/lib",',
            ])
        elif self.use_linux_config:
            # Native Linux paths
            self.premake_content.extend([
                '        "/usr/local/lib",',
                f'        "/usr/local/lib/{self.linux_multiarch_triplet}",',
                f'        "{self.linux_multiarch_libdir}",',
                '        "build/lib",',
            ])
        elif self.use_windows_config:
            # Windows/MSYS2 paths
            self.premake_content.extend([
                '        "/clang64/lib",',
                '        "win-native-deps/lib",',
                '        "build/lib",',
            ])
        else:
            # macOS paths (default)
            self.premake_content.extend([
                '        "/opt/homebrew/lib",',
                '        "/usr/local/lib",',
                '        "build/lib",',
            ])

        # Premake's gmake backend expects archive basenames in links, so put
        # the owner-specific profile directories on the linker search path.
        input_root, radiant_root = sibling_roots()
        for directory in (input_root / 'build/lib/%{cfg.buildcfg}',
                          radiant_root / 'build/lib/%{cfg.buildcfg}',
                          Path('build/lib/%{cfg.platform}/%{cfg.buildcfg}')):
            self.premake_content.append(f'        "{directory}",')
        self.premake_content.extend([
            '    }',
            '    '
        ])

        # Static archives do not propagate transitive link requirements.  Walk the
        # full module closure here; copying only the direct target libraries leaves
        # split runtime tests without providers owned by lambda-data/lambda-lib.
        libraries = list(libraries or [])
        dependencies = list(dependencies or [])
        if 'lambda-runtime-full' in dependencies:
            # the static validation front end needs runtime/Radiant providers.
            # D9.4.4: host-owned trace functions must not bind to a replaceable Node module.
            for host_dependency in ('lambda-rt', 'lambda-radiant-adapter', 'radiant'):
                if host_dependency not in dependencies:
                    dependencies.append(host_dependency)
        configured_targets = {
            target.get('name'): target for target in self.config.get('targets', [])
            if target.get('name')
        }
        dependency_root = {'libraries': dependencies}
        for target_library in self._executable_external_dependencies(dependency_root):
            if target_library not in libraries:
                libraries.append(target_library)

        self._emit_library_build_dependencies(dependencies + libraries)

        # Add library dependencies
        self.premake_content.append('    links {')
        internal_project_links = []

        def add_internal_project_link(project_name: str) -> None:
            if project_name in internal_project_links:
                return
            if not self.use_linux_config and not self._sibling_archive(project_name):
                self.premake_content.append(f'        "{project_name}",')
            internal_project_links.append(project_name)

        def internal_project_artifact(project_name: str) -> str:
            # split test dependencies inherit the source target's link mode;
            # dynamic targets use their configured output directory and prefix.
            target_name = project_name[:-4] if project_name.endswith('-cpp') else project_name
            target = configured_targets.get(target_name, {})
            if target.get('link') == 'dynamic':
                suffix = '.so' if self.use_linux_config else '.dylib'
                prefix = target.get('target_prefix', 'lib')
                output_name = target.get('target_name', project_name)
                filename = f'{prefix}{output_name}{suffix}'
                target_dir = target.get('target_dir', 'build/lib').rstrip('/')
                if target_dir == 'build/lib':
                    return f'../lib/{filename}'
                if os.path.isabs(target_dir):
                    return f'{target_dir}/{filename}'
                return f'../../{target_dir}/{filename}'
            return self._internal_static_archive(project_name)

        # Initialize test frameworks tracking
        test_frameworks_added = []

        # Process dependencies first
        if dependencies:
            # Host-resolved DSOs must precede static providers so GNU ld sees
            # their undefined imports before deciding which archive members to extract.
            dependency_order = sorted(
                dependencies,
                key=lambda dep: 0 if configured_targets.get(dep, {}).get('link') == 'dynamic' else 1)
            for dep in dependency_order:
                if dep == 'criterion':
                    self.premake_content.append('        "criterion",')
                elif dep in ['lambda-runtime-full', 'lambda-data', 'lambda-rt']:
                    # Special handling for MIR, Lambda, Math, and Markup tests
                    if ('mir' in test_name.lower() or 'lambda' in test_name.lower() or 'math' in test_name.lower() or 'markup' in test_name.lower()) and dep == 'lambda-runtime-full':
                        # All tests only need the -cpp versions (C++ project includes all C files)
                        add_internal_project_link('lambda-runtime-full-cpp')
                        add_internal_project_link('lambda-rt-cpp')
                        add_internal_project_link('lambda-data-cpp')
                    else:
                        # Regular tests: only need -cpp version (C++ project includes all C files)
                        add_internal_project_link(f'{dep}-cpp')
                        if dep == 'lambda-runtime-full':
                            # The validation DSO defers active runtime symbols
                            # to its host; link the concrete runtime provider.
                            add_internal_project_link('lambda-rt-cpp')
                    if dep == 'lambda-data':
                        # lambda-data consumes the lower general-purpose archive;
                        # link its concrete mixed-language project for test executables.
                        add_internal_project_link('lambda-lib-cpp')
                    elif dep == 'lambda-rt':
                        # A static wrapper archive contains no objects. Runtime
                        # white-box tests must therefore link the concrete rt
                        # archive and its lower concrete providers in archive
                        # order; otherwise GC/side-stack symbols resolve but
                        # their lib providers remain invisible to the linker.
                        add_internal_project_link('lambda-data-cpp')
                        add_internal_project_link('lambda-lib-cpp')
                elif dep in configured_targets:
                    target = configured_targets[dep]
                    target_sources = target.get('source_files', []) or target.get('sources', [])
                    target_patterns = target.get('source_patterns', [])
                    has_cpp = any(path.endswith('.cpp') for path in target_sources) or any(
                        '*.cpp' in pattern for pattern in target_patterns)
                    has_c = any(path.endswith('.c') for path in target_sources) or any(
                        '*.c' in pattern for pattern in target_patterns)
                    project_name = f'{dep}-cpp' if has_cpp and has_c else dep
                    add_internal_project_link(project_name)

        # Add test framework libraries
        # Add libraries specified in the test configuration
        if libraries:
            for lib in libraries:
                if lib == 'criterion':
                    self.premake_content.append('        "criterion",')
                    # Add Criterion dependencies (required on macOS with Homebrew)
                    self.premake_content.append('        "nanomsg",')
                    self.premake_content.append('        "git2",')
                    test_frameworks_added.append('criterion')
                elif lib == 'gtest':
                    # Don't add to links - let static library handling in linkoptions handle it
                    # This avoids duplicate linking (-lgtest + /path/libgtest.a)
                    test_frameworks_added.append('gtest')
                elif lib == 'gtest_main':
                    # Don't add to links - let static library handling in linkoptions handle it
                    test_frameworks_added.append('gtest')
                else:
                    # Handle other libraries
                    if lib == 'c++fs':
                        # On macOS with modern Clang, filesystem is part of libc++ and doesn't need separate linking
                        # Only add if not on macOS
                        platform = self.config.get('platform', 'macOS')
                        if platform != 'macOS' and 'darwin' not in platform.lower():
                            self.premake_content.append('        "stdc++fs",')
                        # On macOS, we don't need to link anything for filesystem
                    else:
                        # Check if this library is defined in external_libraries first
                        if lib in self.external_libraries:
                            lib_info = self.external_libraries[lib]
                            # Skip libraries with link type "none"
                            if lib_info.get('link') != 'none':
                                # If it's a static library, it will be handled in linkoptions later
                                # If it's dynamic, add it to links using the actual lib flag
                                if lib_info.get('link') == 'dynamic':
                                    lib_path = lib_info.get('lib', '')
                                    if lib_path.startswith('-framework '):
                                        pass  # frameworks handled via linkoptions below
                                    elif lib_path.startswith('-l'):
                                        # Use the actual flag name (strip -l) to avoid -l<name> mismatch
                                        link_name = lib_path[2:]
                                        self.premake_content.append(f'        "{link_name}",')
                                    else:
                                        self.premake_content.append(f'        "{lib}",')
                                # Static libraries are handled in the linkoptions section below
                        else:
                            # Library not found in external definitions, assume it's a system library
                            self.premake_content.append(f'        "{lib}",')

            # Special handling for lambda tests that use Catch2
            if (test_name and 'lambda' in test_name.lower() and 'catch2' in test_name.lower() and
                libraries and any(lib in ['Catch2Main', 'Catch2', 'Catch2Maind', 'Catch2d'] for lib in libraries)):
                # Ensure catch2 is marked as added for lambda tests using Catch2
                if 'catch2' not in test_frameworks_added:
                    test_frameworks_added.append('catch2')

        # Only add criterion to test executables if no other test framework is specified
        if 'criterion' not in test_frameworks_added and 'catch2' not in test_frameworks_added and 'gtest' not in test_frameworks_added:
            self.premake_content.append('        "criterion",')
            # Add Criterion dependencies (required on macOS with Homebrew)
            self.premake_content.append('        "nanomsg",')
            self.premake_content.append('        "git2",')

        # Close the links block
        self.premake_content.extend([
            '    }',
            '    '
        ])

        # Premake treats archive paths in links as library names; raw paths
        # select the owner-built files and become linker prerequisites instead.
        if not self.use_linux_config:
            owner_archives = [self._sibling_archive(name) for name in internal_project_links]
            owner_archives = [archive for archive in owner_archives if archive]
            if owner_archives:
                self.premake_content.append('    linkoptions {')
                for archive in owner_archives:
                    self.premake_content.append(f'        "{archive}",')
                self.premake_content.extend(['    }', '    '])

        # Add external library linkoptions for test-specific libraries
        if libraries:
            external_static_libs = []
            late_static_libs = []  # Static libs that need to come after internal libs (link order)
            for lib_name in libraries:
                if lib_name in self.external_libraries:
                    lib_info = self.external_libraries[lib_name]

                    # Skip libraries with link type "none"
                    if lib_info.get('link') == 'none':
                        continue

                    if lib_info.get('link') == 'static':
                        lib_path = lib_info['lib']
                        if not lib_path.startswith('/'):
                            lib_path = f"../../{lib_path}"

                        # Special handling for tree-sitter libraries - add them to external_static_libs (linkoptions)
                        if lib_name == 'tree-sitter':
                            external_static_libs.append(lib_path)
                        # On Linux/Windows, static libs need to come after internal libs in link order
                        # because internal libraries can have unresolved symbols that these libs provide
                        elif (self.use_linux_config or self.use_windows_config) and lib_name == 'utf8proc':
                            late_static_libs.append((lib_name, lib_path))
                        else:
                            external_static_libs.append(lib_path)

            if self.use_macos_config and any(Path(path).name == 'libthorvg.a' for path in external_static_libs):
                external_static_libs.extend(thorvg_openmp_archives())

            # Linux's GNU linker scans static archives once from left to right.
            # Keep external providers in the final LIBS sequence after Lambda's
            # archives; placing them in ALL_LDFLAGS makes image, MIR, and TLS
            # symbols invisible before their references have been seen.

            # Add late static libraries to links block (must come after internal libs on Linux)
            if late_static_libs:
                # Re-open the links block
                self.premake_content[-2] = '    '  # Remove the closing brace line
                self.premake_content.pop()  # Remove the empty line

                for lib_name, lib_path in late_static_libs:
                    if lib_name == 'utf8proc':
                        # use :libutf8proc.a syntax so the host multiarch libdir is searched.
                        self.premake_content.append('        ":libutf8proc.a",')
                    else:
                        self.premake_content.append(f'        "{lib_path}",')

                # Close the links block again
                self.premake_content.extend([
                    '    }',
                    '    '
                ])

            if external_static_libs:
                if self.use_linux_config:
                    # These archives live outside the normal Linux libdirs;
                    # expose their parent directories before linking them by
                    # basename through the final LIBS sequence.
                    static_lib_dirs = []
                    for lib_path in external_static_libs:
                        lib_dir = os.path.dirname(lib_path)
                        # Premake resolves relative libdirs from the project
                        # root; do not pass the build-directory prefix that
                        # belongs to raw linkoptions paths.
                        if lib_dir.startswith('../../'):
                            lib_dir = lib_dir[6:]
                        if lib_dir and lib_dir not in static_lib_dirs:
                            static_lib_dirs.append(lib_dir)
                    if static_lib_dirs:
                        self.premake_content.append('    libdirs {')
                        for lib_dir in static_lib_dirs:
                            self.premake_content.append(f'        "{lib_dir}",')
                        self.premake_content.extend([
                            '    }',
                            '    '
                        ])

                    self.premake_content.append('    links {')
                    for lib_path in external_static_libs:
                        self.premake_content.append(
                            f'        ":{os.path.basename(lib_path)}",')
                    self.premake_content.extend([
                        '    }',
                        '    '
                    ])
                else:
                    self.premake_content.append('    linkoptions {')
                    for lib_path in external_static_libs:
                        self.premake_content.append(f'        "{lib_path}",')
                    # Windows: add system libs that static libraries depend on
                    if self.use_windows_config:
                        self.premake_content.extend([
                            '        "-lws2_32",',
                            '        "-lwsock32",',
                            '        "-lwinmm",',
                            '        "-lcrypt32",',
                            '        "-lbcrypt",',
                            '        "-ladvapi32",',
                            '        "-lsecur32",',
                            '        "-lwldap32",',
                            '        "-liphlpapi",',
                        ])
                    self.premake_content.extend([
                        '    }',
                        '    '
                    ])

            if self.use_linux_config and internal_project_links:
                # Keep a complete copy of the static closure inside one GNU ld
                # group.  The executable's archives are mutually recursive,
                # so a single left-to-right pass is insufficient even after
                # external providers are placed after the runtime archives.
                group_members = [
                    internal_project_artifact(project_name)
                    for project_name in internal_project_links
                ]
                group_option = '-Wl,--start-group,' + ','.join(
                    group_members) + ',--end-group'
                self.premake_content.append('    linkoptions {')
                self.premake_content.append(f'        "{group_option}",')
                self.premake_content.extend([
                    '    }',
                    '    '
                ])

            if self.use_macos_config and internal_project_links:
                # apple ld scans archives once; keep conditionally compiled
                # providers visible in profile builds without forcing absent
                # symbols in non-profile builds.
                required_symbols = []
                for project_name in internal_project_links:
                    target_name = project_name[:-4] if project_name.endswith('-cpp') else project_name
                    target = configured_targets.get(target_name, {})
                    if target.get('link') == 'dynamic':
                        continue
                    required_symbols.extend(target.get('required_symbols_macos', []))
                if required_symbols:
                    self.premake_content.extend([
                        '    filter "configurations:debug or release_profile"',
                        '    linkoptions {',
                    ])
                    for symbol in required_symbols:
                        self.premake_content.append(
                            f'        "-Wl,-u,{symbol}",')
                    self.premake_content.extend([
                        '    }',
                        '    filter {}',
                        '    '
                    ])

            # Add framework linkoptions for dynamic libraries with -framework prefix
            framework_flags = []
            for lib_name in libraries:
                if lib_name in self.external_libraries:
                    lib_info = self.external_libraries[lib_name]
                    if lib_info.get('link') == 'dynamic':
                        lib_path = lib_info.get('lib', '')
                        if lib_path.startswith('-framework '):
                            framework_flags.append(lib_path)

            if framework_flags:
                self.premake_content.append('    linkoptions {')
                for flag in framework_flags:
                    self.premake_content.append(f'        "{flag}",')
                self.premake_content.extend([
                    '    }',
                    '    '
                ])

        if self.use_linux_config and internal_project_links:
            # Test archives use the explicit GNU group below; retain project
            # dependencies so their archives are built before the test.
            self.premake_content.extend([
                '    dependson {',
            ])
            for project_name in internal_project_links:
                if not self._sibling_archive(project_name):
                    self.premake_content.append(f'        "{project_name}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        if self.use_linux_config and any(
                configured_targets.get(
                    project_name[:-4] if project_name.endswith('-cpp') else project_name,
                    {}).get('link') == 'dynamic'
                for project_name in internal_project_links):
            # Embed self-relative search paths for every test-linked dynamic
            # target so the runner does not depend on LD_LIBRARY_PATH.
            rpath_dirs = ['../build/lib']
            for project_name in internal_project_links:
                target_name = project_name[:-4] if project_name.endswith('-cpp') else project_name
                target = configured_targets.get(target_name, {})
                if target.get('link') != 'dynamic':
                    continue
                target_dir = target.get('target_dir', 'build/lib').rstrip('/')
                if target_dir == 'build/lib' or os.path.isabs(target_dir):
                    continue
                rpath = f'../{target_dir}'
                if rpath not in rpath_dirs:
                    rpath_dirs.append(rpath)
            self.premake_content.extend([
                '    linkoptions {',
            ])
            for rpath_dir in rpath_dirs:
                self.premake_content.append(
                    '        "-Wl,-rpath,\'$$ORIGIN/' + rpath_dir + '\'",'
                )
            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Add external library paths for linking when lambda-runtime-full or lambda-data are used
        has_input_full_deps = any(dep in ['lambda-runtime-full', 'lambda-data'] or dep.startswith('lambda-runtime-full-') or dep.startswith('lambda-data-') for dep in dependencies)
        if has_input_full_deps:
            self.premake_content.extend([
                '    linkoptions {',
            ])

            # Add --start-group only on Linux for circular dependency resolution
            if self.use_linux_config:
                self.premake_content.append('        "-Wl,--start-group",')

            # Add static external libraries with explicit paths like the main lambda program
            if self.use_windows_config:
                # Windows: allow multiple definitions to avoid duplicate _Unwind_Resume from libgcc_eh
                # This is needed because lambda-data DLL includes exception handling code
                self.premake_content.append('        "-Wl,--allow-multiple-definition",')

                # Windows: use the same explicit paths as the main lambda program
                windows_lib_paths = [
                    "../../win-native-deps/lib/libmir.a",
                    "/clang64/lib/libmpdec.a",
                    "../../win-native-deps/lib/libutf8proc.a",
                    "../../win-native-deps/lib/libcurl.a",
                    "/clang64/lib/libnghttp2.a",
                    "/clang64/lib/libiconv.a",
                    "/clang64/lib/libzstd.a",
                    "/clang64/lib/libmbedtls.a",
                    "/clang64/lib/libmbedx509.a",
                    "/clang64/lib/libmbedcrypto.a",
                ]
                for lib_path in windows_lib_paths:
                    self.premake_content.append(f'        "{lib_path}",')
                # Add dynamic system libraries
                self.premake_content.extend([
                    '        "-lz",',
                    '        "-lbz2",',
                    '        "-lfreetype",',
                    '        "-lpng",',
                    '        "-limm32",',
                    '        "-ldbghelp",',
                    '        "-luserenv",',
                ])
                # Non-Windows: use the original approach with external library definitions
                # If lambda-data is a dependency, we need to include curl/ssl/crypto for proper linking
                # since static libraries don't propagate their dependencies in Premake
                # Note: Lambda's custom curl was built with external nghttp2 dependency
                base_libs = ['mpdec', 'utf8proc', 'mir', 'nghttp2', 'curl', 'ssl', 'crypto']
                # Add platform-specific readline library
                base_libs.append('libedit')

                for lib_name in base_libs:
                    if lib_name in self.external_libraries:
                        # Skip if this library should be dynamic
                        if self.external_libraries[lib_name].get('link') == 'dynamic':
                            continue
                        lib_path = self.external_libraries[lib_name]['lib']
                        # Convert to relative path from build directory
                        if not lib_path.startswith('/'):
                            lib_path = f"../../{lib_path}"

                        # Force load nghttp2 on macOS to ensure curl can find its symbols
                        if lib_name == 'nghttp2' and not self.use_windows_config and not self.use_linux_config:
                            self.premake_content.append(f'        "-Wl,-force_load,{lib_path}",')
                        else:
                            self.premake_content.append(f'        "{lib_path}",')

            # Add --end-group only on Linux for circular dependency resolution
            if self.use_linux_config:
                self.premake_content.append('        "-Wl,--end-group",')

            self.premake_content.extend([
                '    }',
                '    ',
                '    -- Add dynamic libraries',
                '    links {'
            ])

            # Add dynamic libraries (not frameworks)
            for lib_name in self.external_libraries:
                if self.external_libraries[lib_name].get('link') == 'dynamic':
                    lib_flag = self.external_libraries[lib_name]['lib']
                    # Skip frameworks (they go in linkoptions)
                    if lib_flag.startswith('-framework '):
                        continue
                    if lib_flag.startswith('-l'):
                        lib_flag = lib_flag[2:]  # Remove -l prefix
                    self.premake_content.append(f'        "{lib_flag}",')

            # Add system libraries that libedit depends on (Linux only)
            if not self.use_windows_config:
                self.premake_content.append('        "ncurses",')

            self.premake_content.extend([
                '    }',
                '    ',
            ])

            self.premake_content.extend([
                '    -- Add tree-sitter libraries using linkoptions to append to LIBS section',
                '    linkoptions {',
            ])

            self.premake_content.extend([
                '    }',
                '    ',
                '    -- Add macOS frameworks',
                '    linkoptions {'
            ])

            # Add macOS frameworks using linkoptions
            for lib_name in self.external_libraries:
                if self.external_libraries[lib_name].get('link') == 'dynamic':
                    lib_flag = self.external_libraries[lib_name]['lib']
                    if lib_flag.startswith('-framework '):
                        self.premake_content.append(f'        "{lib_flag}",')

            self.premake_content.extend([
                '    }',
                '    '
            ])

        # runtime test hosts can load modules without linking them (D9.4.4-D9.4.6).
        if ('lambda-runtime-full' in dependencies or
                all(dep in dependencies for dep in ('lambda-rt', 'radiant'))) or any(
                configured_targets.get(dep, {}).get('link') == 'dynamic' for dep in dependencies):
            self.premake_content.extend(self._host_export_link_options())

        # Add build options based on source file type
        is_cpp_test = source.endswith('.cpp')
        base_compiler, _ = self._get_compiler_info()
        build_opts = self._get_build_options(base_compiler)

        if is_cpp_test:
            if cpp_flags:
                build_opts.append(cpp_flags)
            # Add special flags for C++ tests
            if special_flags:
                # Handle special_flags as either string or list
                if isinstance(special_flags, str):
                    flag_list = special_flags.split()
                else:
                    flag_list = special_flags

                for flag in flag_list:
                    if flag == '-lstdc++':
                        self.premake_content.extend([
                            '    links { "stdc++" }',
                            '    '
                        ])
                    else:
                        build_opts.append(flag)
        else:
            # For C files, check if special flags contain a std flag
            has_std_flag = False
            if special_flags:
                # Handle special_flags as either string or list
                if isinstance(special_flags, str):
                    flag_list = special_flags.split()
                else:
                    flag_list = special_flags

                for flag in flag_list:
                    if flag.startswith('-std='):
                        has_std_flag = True
                    build_opts.append(flag)

            # Only add default C99 standard if no std flag was specified
            if not has_std_flag:
                build_opts.append('-std=c99')

        # Note: Previously had a workaround for gtest string_view PrintStringTo issue
        # This was fixed by ensuring /opt/homebrew/include comes before /usr/local/include
        # in build_lambda_config.json, so the correct gtest headers are found first

        self.premake_content.extend([
            '    buildoptions {',
        ])
        for opt in build_opts:
            self.premake_content.append(f'        "{opt}",')

        self.premake_content.extend([
            '    }',
            '    ',
        ])

        # Add pthread for Windows test executables (needed by mempool.c, memtrack.c, etc.)
        if self.use_windows_config:
            if 'pthread' in self.external_libraries:
                lib_path = self.external_libraries['pthread']['lib']
                self.premake_content.extend([
                    '    linkoptions {',
                    f'        "{lib_path}",',
                    '    }',
                    '    ',
                ])

        # Force only Tree-sitter libraries explicitly requested by a test.
        # Lambda-data no longer references a production Tree-sitter parser, so
        # implicit grammar archives would keep the retired runtime dependency alive.
        requested_tree_sitter = [lib for lib in libraries if lib.startswith('tree-sitter')]
        if any(dep == 'lambda-data' for dep in dependencies) and requested_tree_sitter:
            self.premake_content.extend([
                '    filter {}',
                '    linkoptions {',
            ])

            if self.use_linux_config:
                # Linux: use --whole-archive
                self.premake_content.append('        "-Wl,--whole-archive",')
                # Explicit reference-parser tests need their requested
                # archives kept live after the data library is linked.
                for lib_name in requested_tree_sitter:
                    if lib_name in self.external_libraries:
                        lib_path = self.external_libraries[lib_name]['lib']
                        if not lib_path.startswith('/'):
                            lib_path = f"../../{lib_path}"
                        self.premake_content.append(f'        "{lib_path}",')
                self.premake_content.append('        "-Wl,--no-whole-archive",')
            elif self.use_macos_config:
                # macOS: use -force_load for each library
                for lib_name in requested_tree_sitter:
                    if lib_name in self.external_libraries:
                        lib_path = self.external_libraries[lib_name]['lib']
                        if not lib_path.startswith('/'):
                            lib_path = f"../../{lib_path}"
                        self.premake_content.append(f'        "-Wl,-force_load,{lib_path}",')
            else:
                # Default: just link normally without forcing symbol inclusion
                for lib_name in requested_tree_sitter:
                    if lib_name in self.external_libraries:
                        lib_path = self.external_libraries[lib_name]['lib']
                        if not lib_path.startswith('/'):
                            lib_path = f"../../{lib_path}"
                        self.premake_content.append(f'        "{lib_path}",')

            self.premake_content.extend([
                '    }',
                '    ',
            ])

        # Test executables default to fast debug builds without ASan. Keep ASan
        # opt-in for targeted sanitizer test runs.
        enable_sanitizer_tests = self.config.get('enable_sanitizer_tests', False)
        if enable_sanitizer_tests and not disable_sanitizer_override:
            platforms_config = self.config.get('platforms', {})
            disable_sanitizer = False
            if self.use_windows_config:
                windows_config = platforms_config.get('windows', {})
                disable_sanitizer = windows_config.get('disable_sanitizer', True)
            else:
                linux_config = platforms_config.get('linux', {})
                disable_sanitizer = linux_config.get('disable_sanitizer', False)
        else:
            disable_sanitizer = True

        if not disable_sanitizer:
            self.premake_content.extend([
                '    -- AddressSanitizer for test projects (opt-in)',
                '    filter { "configurations:debug_asan", "not platforms:Linux_x64" }',
                '        buildoptions { "-fsanitize=address", "-fno-omit-frame-pointer" }',
                '        linkoptions { "-fsanitize=address" }',
                '    ',
                '    filter {}',
                '    ',
            ])

        self.premake_content.append('')

    def generate_main_program(self) -> None:
        """Generate the main Lambda program executable"""
        output = self.config.get('output', 'lambda.exe')
        source_files = self.config.get('source_files', [])
        source_dirs = self.config.get('source_dirs', [])
        dependencies = []

        # Extract main program dependencies from libraries
        for lib in self.config.get('libraries', []):
            # Handle both string and object formats
            if isinstance(lib, str):
                # String format: just library name
                if lib not in ['criterion'] and not lib.startswith('tree-sitter'):
                    dependencies.append(lib)
            elif isinstance(lib, dict):
                lib_name = lib.get('name', '')
                if lib_name not in ['criterion'] and not lib_name.startswith('tree-sitter'):
                    # Tree-sitter grammars are reference-only or Jube-module
                    # dependencies; the static Lambda host must not absorb them.
                    dependencies.append(lib_name)

        # Add platform-specific libraries for Windows
        # Platform-specific libraries may override global ones for correct ordering
        platforms_config = self.config.get('platforms', {})
        if self.use_windows_config:
            windows_config = platforms_config.get('windows', {})
            for lib in windows_config.get('libraries', []):
                lib_name = lib.get('name', '')
                if lib_name and lib_name not in ['criterion'] and not lib_name.startswith('tree-sitter'):
                    # Remove from current position if it exists (to respect platform ordering)
                    if lib_name in dependencies:
                        dependencies.remove(lib_name)
                    dependencies.append(lib_name)

        # Add platform-specific libraries for Linux
        # Platform-specific libraries may override global ones for correct ordering
        if self.use_linux_config:
            linux_config = platforms_config.get('linux', {})
            for lib in linux_config.get('libraries', []):
                lib_name = lib.get('name', '')
                if lib_name and lib_name not in ['criterion']:
                    # Remove from current position if it exists (to respect platform ordering)
                    if lib_name in dependencies:
                        dependencies.remove(lib_name)
                    dependencies.append(lib_name)

        # Add platform-specific libraries for macOS
        import platform
        current_platform = platform.system()
        if current_platform == 'Darwin':
            macos_config = platforms_config.get('macos', {})
            for lib in macos_config.get('libraries', []):
                lib_name = lib.get('name', '')
                if lib_name and lib_name not in dependencies and not lib_name.startswith('tree-sitter'):
                    dependencies.append(lib_name)

        # Filter out libraries excluded by variant (e.g., cli headless build)
        if self.variant:
            variant_config = self.variant_config
            exclude_libs = set(variant_config.get('exclude_libraries', []))
            exclude_macos_libs = set(variant_config.get('exclude_macos_libraries', [])) - set(
                variant_config.get('restore_macos_libraries', []))
            all_excluded = exclude_libs | exclude_macos_libs
            if all_excluded:
                vlog(f"DEBUG: Variant '{self.variant}' excluding libraries: {all_excluded}")
                dependencies = [d for d in dependencies if d not in all_excluded]

        # Module-only archives belong to explicit module targets, never the static host.
        module_only = {lib['name'] for lib in self.config.get('libraries', [])
                       if isinstance(lib, dict) and lib.get('module_only')}
        dependencies = [d for d in dependencies if d not in module_only]

        # Keep the main executable's platform closure aligned with optional feature probes.
        dependencies = [d for d in dependencies
                         if d not in self.external_libraries or
                         not self.external_libraries[d].get('optional') or
                         optional_library_available(self.external_libraries[d])]
        release_excluded_libraries = self._release_excluded_libraries()

        # NOTE: dev_libraries (ginac, cln, gmp, criterion, catch2) are NOT included
        # in the main program - they are only for development and testing

        # Remove .exe extension for project name and adjust for platform
        main_kind = self.variant_config.get('main_kind', 'ConsoleApp')
        if main_kind not in ('ConsoleApp', 'SharedLib'):
            raise ValueError(f'Unsupported main target kind: {main_kind}')
        project_name = os.path.splitext(output)[0] if main_kind == 'SharedLib' else output.replace('.exe', '')

        # Use platform-specific target names
        target_name = project_name
        target_extension = self.variant_config.get('target_extension', os.path.splitext(output)[1] if main_kind == 'SharedLib' else '.exe')

        # Add files from source directories explicitly
        all_source_files = source_files[:]

        # Get global exclusions and additions first
        exclude_files = self.config.get('exclude_source_files', []).copy()
        additional_files = self.config.get('additional_source_files', []).copy()

        # Then add platform-specific exclusions and additions
        platforms_config = self.config.get('platforms', {})
        if self.use_windows_config:
            windows_config = platforms_config.get('windows', {})
            exclude_files.extend(windows_config.get('exclude_source_files', []))
            additional_files.extend(windows_config.get('additional_source_files', []))
        elif self.use_linux_config:
            linux_config = platforms_config.get('linux', {})
            exclude_files.extend(linux_config.get('exclude_source_files', []))
            additional_files.extend(linux_config.get('additional_source_files', []))
        elif self.use_macos_config:
            macos_config = platforms_config.get('macos', {})
            exclude_files.extend(macos_config.get('exclude_source_files', []))
            additional_files.extend(macos_config.get('additional_source_files', []))

        for source_dir in source_dirs:
            c_pattern = f"{source_dir}/*.c"
            cpp_pattern = f"{source_dir}/*.cpp"

            # Find all C files (one level only, non-recursive)
            c_files = glob_premake_paths(c_pattern)
            all_source_files.extend(c_files)

            # Find all C++ files (one level only, non-recursive)
            cpp_files = glob_premake_paths(cpp_pattern)
            all_source_files.extend(cpp_files)

            # Find Objective-C++ files on macOS (one level only, non-recursive)
            if self.use_macos_config:
                mm_pattern = f"{source_dir}/*.mm"
                mm_files = glob_premake_paths(mm_pattern)
                all_source_files.extend(mm_files)

        # Remove excluded files first: an excluded .mm must not suppress its
        # _stub.cpp below (the no-GUI variant drops the .mm and builds the stub)
        if exclude_files:
            all_source_files = [f for f in all_source_files if f not in exclude_files]
        patterns = self.variant_config.get('exclude_source_globs', [])
        if patterns:
            all_source_files = [f for f in all_source_files
                                if not any(fnmatch.fnmatchcase(f, pattern) for pattern in patterns)]

        # On macOS, remove _stub.cpp files when a platform-specific .mm exists
        # e.g., rdt_video_stub.cpp is excluded when rdt_video_avf.mm is present
        if self.use_macos_config:
            mm_basenames = set()
            for f in all_source_files:
                if f.endswith('.mm'):
                    # Extract the base name before the platform suffix
                    # e.g., radiant/rdt_video_avf.mm -> rdt_video
                    import re
                    base = os.path.basename(f)
                    m = re.match(r'(.+?)_(?:avf|mac|macos|cg)\.mm$', base)
                    if m:
                        mm_basenames.add((os.path.dirname(f), m.group(1)))
            if mm_basenames:
                all_source_files = [
                    f for f in all_source_files
                    if not any(
                        os.path.dirname(f) == d and os.path.basename(f) == f'{base}_stub.cpp'
                        for d, base in mm_basenames
                    )
                ]

        # Add additional platform-specific files
        if additional_files:
            all_source_files.extend(additional_files)

        self.premake_content.extend([
            f'project "{project_name}"',
            f'    kind "{main_kind}"',
            '    language "C++"',  # Use C++ as primary language since we have mixed sources
            '    targetdir "."',
            f'    objdir "{self.config.get("object_dir", "build/obj/%{prj.name}")}"',
            '    filter "configurations:coverage"',
            f'        targetdir "{self.coverage_bin_dir}"',
            '    filter {}',
            f'    targetname "{target_name}"',
            f'    targetextension "{target_extension}"',
        ])
        if main_kind == 'SharedLib':
            self.premake_content.append('    targetprefix ""')
        if self.variant_config.get('debug_target_suffix'):
            self.premake_content.extend([
                '    filter "configurations:debug"',
                f'        targetname "{target_name}{self.variant_config["debug_target_suffix"]}"',
            ])
        self.premake_content.extend([
            '    filter "configurations:release_profile"',
            f'        targetname "{target_name}-profile"',
            '    filter "configurations:debug_asan"',
            f'        targetname "{target_name}-debug-asan"',
            '    filter {}',
            '    ',
            '    files {',
        ])

        # Add all source files explicitly
        for source in all_source_files:
            self.premake_content.append(f'        "{source}",')

        self.premake_content.extend([
            '    }',
            '    ',
        ])

        for configuration in ('release', 'release_profile'):
            release_exclude_files = self.config.get(
                configuration + '_exclude_source_files',
                self.config.get('release_exclude_source_files', []))
            if not release_exclude_files:
                continue
            self.premake_content.extend([
                f'    filter "configurations:{configuration}"',
                '        removefiles {',
            ])
            for release_exclude_file in release_exclude_files:
                self.premake_content.append(f'            "{release_exclude_file}",')
            self.premake_content.extend([
                '        }',
                '    filter {}',
                '    ',
            ])

        # Add include directories using consolidated includes
        all_includes = []

        # Add consolidated global and platform-specific includes first
        consolidated_includes = self._get_consolidated_includes()
        all_includes.extend(consolidated_includes)

        # Add default main program includes
        all_includes.extend([
            ".",
            str(sibling_roots()[0] / "lib/mem-pool/include"),
        ])
        # Add external library include paths (excluding dev_libraries)
        dev_lib_names = {lib.get('name', '') if isinstance(lib, dict) else lib
                        for lib in self.config.get('dev_libraries', [])}

        for lib_name, lib_info in self.external_libraries.items():
            if lib_name.startswith('tree-sitter'):
                continue
            # Skip libraries with link type "none"
            if lib_info.get('link') == 'none':
                continue
            # Skip dev libraries
            if lib_name in dev_lib_names:
                continue
            if lib_info['include']:
                all_includes.append(lib_info['include'])

        # Remove duplicates while preserving order
        seen = set()
        unique_includes = []
        for include in all_includes:
            if include and include not in seen:
                unique_includes.append(include)
                seen.add(include)

        if unique_includes:
            self.premake_content.extend([
                '    includedirs {',
            ])
            for include_path in unique_includes:
                self.premake_content.append(f'        "{include_path}",')
            self.premake_content.extend([
                '    }',
                '    '
            ])

        self.premake_content.extend([
            '    libdirs {',
        ])

        # Add platform-specific library paths
        if self.use_windows_config:
            self.premake_content.extend([
                '        "/clang64/lib",',
                '        "win-native-deps/lib",',
                '        "build/lib",',
            ])
        else:
            self.premake_content.extend([
                '        "/opt/homebrew/lib",',
                '        "/usr/local/lib",',
            ])

        self.premake_content.extend([
            '    }',
            '    '
        ])

        # Add static library linkoptions
        self._emit_library_build_dependencies(dependencies)
        static_libs = []
        debug_only_static_libs = []
        frameworks = []
        dynamic_libs = []

        for dep in dependencies:
            if dep in self.external_libraries:
                lib_info = self.external_libraries[dep]

                # Skip libraries with link type "none"
                if lib_info.get('link') == 'none':
                    continue

                lib_path = lib_info['lib']

                if lib_info.get('link') == 'dynamic':
                    if lib_path.startswith('-framework '):
                        frameworks.append(lib_path)
                    elif lib_path.startswith('-l'):
                        dynamic_libs.append(lib_path.replace('-l', ''))
                    else:
                        dynamic_libs.append(lib_path)
                else:
                    # Static library
                    if not lib_path.startswith('/') and not lib_path.startswith('-l'):
                        lib_path = f"../../{lib_path}"
                    if dep in release_excluded_libraries:
                        debug_only_static_libs.append(lib_path)
                    else:
                        static_libs.append(lib_path)

        # Add static libraries to linkoptions
        if static_libs:
            self.premake_content.append('    linkoptions {')
            for lib_path in static_libs:
                self.premake_content.append(f'        "{lib_path}",')

            # Add platform-specific additional libraries for static linking
            # These are the same libraries that test projects include
            # Note: Lambda's custom curl was built with external nghttp2 dependency
            base_libs = ['mpdec', 'utf8proc', 'mir', 'nghttp2', 'curl', 'ssl', 'crypto', 'hpdf']
            # Add platform-specific readline library
            if self.use_windows_config:
                # Windows: skip readline/ncurses to avoid DLL dependencies
                pass
            else:
                base_libs.append('libedit')

            # Link only libraries in this target's resolved dependency closure.
            for lib_name in base_libs:
                if lib_name in dependencies and lib_name in self.external_libraries:
                    lib_info = self.external_libraries[lib_name]

                    # Skip libraries with link type "none"
                    if lib_info.get('link') == 'none':
                        continue

                    if lib_info.get('link') != 'dynamic':
                        lib_path = lib_info['lib']
                        if not lib_path.startswith('/') and lib_path:
                            lib_path = f"../../{lib_path}"
                        if lib_path and lib_path != "../../":
                            # Force load nghttp2 on macOS to ensure curl can find its symbols
                            if lib_name == 'nghttp2' and not self.use_windows_config and not self.use_linux_config:
                                self.premake_content.append(f'        "-Wl,-force_load,{lib_path}",')
                            else:
                                self.premake_content.append(f'        "{lib_path}",')

            # Add OpenGL libraries for Linux (must come after ThorVG static library)
            # Skip for headless CLI variant which excludes ThorVG
            if self.use_linux_config and not self.variant:
                self.premake_content.append('        -- OpenGL and OpenMP libraries (required by ThorVG)')
                self.premake_content.append('        "-lGL",')
                self.premake_content.append('        "-lGLU",')
                self.premake_content.append('        "-lgomp",')

            self.premake_content.extend([
                '    }',
                '    '
            ])

        # Keep any explicitly configured debug-only archives out of optimized
        # host configurations. The Lambda Tree-sitter archive is retained by
        # debug and debug_asan; lambda-cst adds it separately.
        if debug_only_static_libs:
            for configuration in ('debug', 'debug_asan'):
                self.premake_content.extend([
                    f'    filter "configurations:{configuration}"',
                    '        linkoptions {',
                ])
                for lib_path in debug_only_static_libs:
                    self.premake_content.append(f'            "{lib_path}",')
                self.premake_content.extend([
                    '        }',
                    '    ',
                ])
            self.premake_content.extend([
                '    filter {}',
                '    ',
            ])

        # Variant link diagnostics belong to the executable, never generated Lua edits.
        if self.variant_config.get('linker_flags'):
            self.premake_content.append('    linkoptions {')
            for flag in self.variant_config['linker_flags']:
                self.premake_content.append(f'        {json.dumps(flag)},')
            self.premake_content.extend(['    }', '    '])

        # Add platform-specific linker options
        output = self.config.get('output', 'lambda.exe')
        if 'linux' in output.lower():
            # Linux-specific static libraries
            self.premake_content.extend([
                '    -- Linux cross-compilation static libraries',
                '    filter "platforms:Linux_x64"',
                '        linkoptions {',
            ])

            # Add Linux static libraries from config
            linux_libs = []
            for dep in dependencies:
                if dep in self.external_libraries:
                    if dep in release_excluded_libraries:
                        continue
                    lib_info = self.external_libraries[dep]

                    # Skip libraries with link type "none"
                    if lib_info.get('link') == 'none':
                        continue

                    if lib_info.get('link') == 'static':
                        lib_path = lib_info['lib']
                        if not lib_path.startswith('/'):
                            lib_path = f"../../{lib_path}"
                        linux_libs.append(lib_path)

            for lib_path in linux_libs:
                self.premake_content.append(f'            "{lib_path}",')

            self.premake_content.extend([
                '        }',
                '    ',
                '    filter {}',
                '    '
            ])

        # Add dynamic libraries and frameworks (macOS only)
        # Always add dynamic libraries section for cross-platform compatibility
        self.premake_content.extend([
            '    -- Dynamic libraries',
            '    filter "platforms:native"',
            '        links {',
        ])

        # Add all dynamic libraries
        for lib in dynamic_libs:
            self.premake_content.append(f'            "{lib}",')

        # Add Windows system libraries if on Windows
        if self.use_windows_config:
            windows_dynamic_libs = []
            for dep in dependencies:
                if dep in self.external_libraries:
                    lib_info = self.external_libraries[dep]
                    if lib_info.get('link') == 'dynamic':
                        lib_flag = lib_info['lib']
                        if lib_flag.startswith('-l'):
                            lib_flag = lib_flag[2:]  # Remove -l prefix
                        if lib_flag not in dynamic_libs:
                            windows_dynamic_libs.append(lib_flag)

            for lib in windows_dynamic_libs:
                self.premake_content.append(f'            "{lib}",')

        self.premake_content.extend([
            '        }',
            '    '
        ])

        import platform
        current_platform = platform.system()

        # Only add frameworks on macOS
        if frameworks and current_platform == 'Darwin':
            self.premake_content.extend([
                '        linkoptions {',
            ])
            for framework in frameworks:
                self.premake_content.append(f'            "{framework}",')
            self.premake_content.extend([
                '        }',
                '    ',
                '    filter {}',
                '    '
            ])
        else:
            self.premake_content.extend([
                '    filter {}',
                '    '
            ])

        # Add build options with separate handling for C and C++ files
        base_compiler, _ = self._get_compiler_info()
        build_opts = self._get_build_options(base_compiler)

        self.premake_content.extend([
            '    buildoptions {',
        ])
        for opt in build_opts:
            self.premake_content.append(f'        "{opt}",')
        self.premake_content.extend([
            '    }',
            '    ',
            '    -- C++ specific options',
            '    filter "files:**.cpp"',
        ])
        cpp_standard = self._get_cpp_standard()
        self.premake_content.extend([
            f'        buildoptions {{ "-std={cpp_standard}" }}',
            '    ',
            '    -- C specific options',
            '    filter "files:**.c"',
            '        buildoptions { "-std=c11" }',
            '    ',
            '    filter {}',
            '    ',
        ])

        if self.use_macos_config:
            platforms_config = self.config.get('platforms', {})
            macos_config = platforms_config.get('macos', {})
            linker_flags = macos_config.get('linker_flags', [])
            # an embedded host purpose string is required before macOS can request microphone consent.
            info_plist = macos_config.get('info_plist')
            if info_plist:
                relative = os.path.relpath(info_plist, self._premake_location())
                option = '-Wl,-sectcreate,__TEXT,__info_plist,' + relative
                self.premake_content.append('    linkoptions { ' + json.dumps(option) + ' }')
            if linker_flags:
                self.premake_content.append('    linkoptions {')
                for flag in linker_flags:
                    opt = f'-{flag}' if not flag.startswith('-') else flag
                    self.premake_content.append(f'        "{opt}",')
                self.premake_content.extend([
                    '    }',
                    '    ',
                ])

        if self.use_windows_config:
            # PE modules need an import library generated from the host's real exports.
            windows_config = self.config.get('platforms', {}).get('windows', {})
            host_flags = windows_config.get('host_linker_flags', [])
            if host_flags:
                self.premake_content.append('    linkoptions {')
                for flag in host_flags:
                    opt = f'-{flag}' if not flag.startswith('-') else flag
                    self.premake_content.append(f'        "{opt}",')
                self.premake_content.extend(['    }', '    '])

        # Jube modules resolve their host ABI from the executable; export only
        # the allowlist, in every host configuration so debug enforces it too.
        self.premake_content.extend(self._host_export_link_options())

        self.premake_content.extend([
            '    defines {',
            '        "_GNU_SOURCE",',
        ])

        # Add Windows-specific defines for the main lambda project
        if self.use_windows_config:
            self.premake_content.extend([
                '        "WIN32",',
                '        "_WIN32",',
                '        "NATIVE_WINDOWS_BUILD",',
                '        "CURL_STATICLIB",',
                '        "UTF8PROC_STATIC",',
            ])

        # Add variant-specific defines (e.g., LAMBDA_HEADLESS for cli build)
        variant_defines = self.config.get('defines', [])
        for d in variant_defines:
            self.premake_content.append(f'        "{d}",')

        self.premake_content.extend([
            '    }',
            '    ',
            ''
        ])

        self._emit_file_rules(self.config.get("file_rules", []))

        # Memtrack poison enforcement: force-include lib/mem.h and define MEMTRACK_POISON_RAW_ALLOC
        # for lambda/ and radiant/ source files (not lib/ — which implements the allocator itself)
        if self.config.get('memtrack_poison', False):
            poison_dirs = self.config.get('memtrack_poison_dirs', ['lambda', 'radiant'])
            exempt_files = self.config.get('memtrack_poison_exempt', [])
            for pdir in poison_dirs:
                self.premake_content.extend([
                    f'    -- Memtrack poison enforcement for {pdir}/',
                    f'    filter "files:{pdir}/**"',
                    f'        buildoptions {{ "-include {sibling_roots()[0] / "lib/mem.h"}", "-DMEMTRACK_POISON_RAW_ALLOC" }}',
                    '    ',
                ])
            # Exempt specific files (e.g., WASM build, tree-sitter bindings)
            for exempt in exempt_files:
                self.premake_content.extend([
                    f'    filter "files:{exempt}"',
                    '        buildoptions { "-UMEMTRACK_POISON_RAW_ALLOC" }',
                    '    ',
                ])
            self.premake_content.extend([
                '    filter {}',
                '    ',
            ])

        self._emit_host_sanitizer_options()

    def generate_premake_file(self, output_path: str = "premake5.lua") -> None:
        """Generate the complete premake5.lua file"""
        vlog(f"DEBUG: Starting premake file generation, output_path={output_path}")

        # Determine platform from filename or current platform detection
        platform_name = "unknown"
        if "mac" in output_path.lower():
            platform_name = "macOS"
        elif "lin" in output_path.lower():
            platform_name = "Linux"
        elif "win" in output_path.lower():
            platform_name = "Windows"
        elif self.use_macos_config:
            platform_name = "macOS"
        elif self.use_linux_config:
            platform_name = "Linux"
        elif self.use_windows_config:
            platform_name = "Windows"

        self.premake_content = []

        # Add header comment with platform information
        self.premake_content.extend([
            f'-- Generated by utils/generate_premake.py for {platform_name}',
            '-- Lambda Build System Premake5 Configuration',
            f'-- Platform: {platform_name}',
            '-- DO NOT EDIT MANUALLY - Regenerate using: python3 utils/generate_premake.py',
            '',
        ])

        vlog(f"DEBUG: Added header comment for {platform_name}")

        # Generate all sections
        self.generate_archive_link_deps()
        self.generate_windows_archive_rebuild()
        vlog("DEBUG: Generating workspace...")
        self.generate_workspace()
        vlog("DEBUG: Generating library projects...")
        self.generate_library_projects()
        vlog("DEBUG: Generating complex libraries...")
        self.generate_complex_libraries()
        # The default host is lambda-exe; only standalone variants use the
        # legacy source-assembled main program.
        if self.variant:
            vlog("DEBUG: Generating variant main program...")
            self.generate_main_program()
        vlog("DEBUG: Generating test projects...")
        self.generate_test_projects()

        vlog(f"DEBUG: Total premake content lines: {len(self.premake_content)}")

        # Write to file
        try:
            vlog(f"DEBUG: Attempting to write to {output_path}")
            with open(output_path, 'w') as f:
                content_str = '\n'.join(self.premake_content)
                f.write(content_str)
                vlog(f"DEBUG: Successfully wrote {len(content_str)} characters to {output_path}")
            vlog(f"Generated {platform_name} premake file: {output_path}")

        except IOError as e:
            elog(f"Error writing {output_path}: {e}")
            sys.exit(1)
        self._write_host_export_file(output_path)

    def validate_config(self) -> bool:
        """Validate the JSON configuration"""
        required_sections = ['libraries']
        for section in required_sections:
            if section not in self.config:
                elog(f"Error: Missing required section '{section}' in configuration")
                return False

        # Test section is optional for non-test builds (like Linux cross-compilation)
        if 'test' in self.config:
            test_config = self.config['test']
            if 'test_suites' not in test_config:
                elog("Error: Missing 'test_suites' in test configuration")
                return False

        return True

def main():
    """Main entry point"""
    global _VERBOSE
    _VERBOSE = ('--verbose' in sys.argv) or ('-V' in sys.argv)
    vlog(f"DEBUG: sys.argv = {sys.argv}")

    config_file = "build_lambda_config.json"
    output_file = None  # Will be determined based on platform
    explicit_platform = None
    variant = None  # Build variant (e.g., 'cli' for headless build)
    target_architecture = None

    # Parse command line arguments
    i = 1
    while i < len(sys.argv):
        arg = sys.argv[i]
        if arg in ['--verbose', '-V']:
            i += 1
        elif arg in ['--output', '-o'] and i + 1 < len(sys.argv):
            output_file = sys.argv[i + 1]
            i += 2
        elif arg in ['--config', '-c'] and i + 1 < len(sys.argv):
            config_file = sys.argv[i + 1]
            i += 2
        elif arg in ['--platform', '-p'] and i + 1 < len(sys.argv):
            explicit_platform = sys.argv[i + 1].lower()
            i += 2
        elif arg in ['--variant', '-v'] and i + 1 < len(sys.argv):
            variant = sys.argv[i + 1].lower()
            i += 2
        elif arg == '--architecture' and i + 1 < len(sys.argv):
            target_architecture = sys.argv[i + 1].lower()
            i += 2
        elif arg.endswith('.json'):
            config_file = arg
            i += 1
        elif arg.endswith('.lua'):
            output_file = arg
            i += 1
        else:
            # Assume it's a config file if not a lua file
            if i == 1:
                config_file = arg
            elif i == 2 and output_file is None:
                output_file = arg
            i += 1

    # Determine platform if not explicitly set via output filename
    if output_file is None:
        # Auto-detect platform and generate appropriate filename
        current_platform = platform.system()
        if explicit_platform:
            if explicit_platform in ['mac', 'macos', 'darwin']:
                output_file = "premake5.mac.lua"
            elif explicit_platform in ['linux', 'lin']:
                output_file = "premake5.lin.lua"
            elif explicit_platform in ['windows', 'win']:
                output_file = "premake5.win.lua"
            else:
                elog(f"Error: Unknown platform '{explicit_platform}'. Use 'mac', 'linux', or 'windows'")
                sys.exit(1)
        elif current_platform == 'Darwin':
            output_file = "premake5.mac.lua"
        elif current_platform == 'Linux':
            output_file = "premake5.lin.lua"
        elif current_platform == 'Windows' or current_platform.startswith('MINGW') or current_platform.startswith('MSYS'):
            output_file = "premake5.win.lua"
        else:
            elog(f"Warning: Unknown platform '{current_platform}', defaulting to premake5.mac.lua")
            output_file = "premake5.mac.lua"

    vlog(f"DEBUG: Final config_file={config_file}, output_file={output_file}, variant={variant}")

    # Generate Premake5 configuration
    generator = PremakeGenerator(config_file, explicit_platform, variant,
                                 target_architecture=target_architecture)
    generator.parse_config()

    if not generator.validate_config():
        sys.exit(1)

    generator.generate_premake_file(output_file)
    vlog(f"Premake5 migration completed successfully!")
    vlog(f"Generated platform-specific file: {output_file}")
    vlog(f"Next steps:")
    vlog(f"  1. Run: premake5 gmake2 --file={output_file}")
    vlog(f"  2. Run: make -C build/premake config=debug_native")
    vlog(f"")
    vlog(f"To generate for other platforms, use:")
    vlog(f"  python3 utils/generate_premake.py --platform mac")
    vlog(f"  python3 utils/generate_premake.py --platform linux")
    vlog(f"  python3 utils/generate_premake.py --platform windows")

if __name__ == "__main__":
    main()
