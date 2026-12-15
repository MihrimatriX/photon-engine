# photon_engine.py — PhotonEngine Python ctypes bağlayıcısı (sıfır dış bağımlılık).
# libphoton_c.so / photon_c.dll / libphoton_c.dylib paylaşılan kitaplığını yükleyip
# sahne kurma, proje/model yükleme ve PNG/EXR/float-tampon render arayüzü sunar.

from __future__ import annotations

import ctypes
import os
import sys
from pathlib import Path
from typing import List, Optional, Tuple


class PhotonError(RuntimeError):
    """PhotonEngine C ABI hata sarmalayıcısı."""


def _candidate_library_paths() -> List[Path]:
    env_path = os.environ.get("PHOTON_C_LIB")
    candidates: List[Path] = []
    if env_path:
        candidates.append(Path(env_path))

    repo_root = Path(__file__).resolve().parent.parent
    if sys.platform == "win32":
        names = ["photon_c.dll", "libphoton_c.dll"]
    elif sys.platform == "darwin":
        names = ["libphoton_c.dylib"]
    else:
        names = ["libphoton_c.so"]

    search_dirs = [
        repo_root / "build" / "fetch-release",
        repo_root / "build" / "release",
        repo_root / "build" / "debug",
        repo_root / "build",
        Path.cwd(),
    ]
    for d in search_dirs:
        for name in names:
            candidates.append(d / name)
            candidates.append(d / "Release" / name)
            candidates.append(d / "Debug" / name)
    return candidates


def _load_library(lib_path: Optional[str] = None) -> ctypes.CDLL:
    if lib_path:
        lib = ctypes.CDLL(lib_path)
    else:
        lib = None
        for p in _candidate_library_paths():
            if p.is_file():
                lib = ctypes.CDLL(str(p))
                break
        if lib is None:
            raise PhotonError(
                "libphoton_c paylaşılan kitaplığı bulunamadı. PHOTON_C_LIB ortam değişkenini ayarlayın "
                "veya `cmake --build build/fetch-release --target photon_c` ile derleyin."
            )

    c_vp = ctypes.c_void_p
    c_cp = ctypes.c_char_p
    c_f = ctypes.c_float
    c_i = ctypes.c_int

    lib.photon_version.argtypes = []
    lib.photon_version.restype = c_cp

    lib.photon_last_error.argtypes = []
    lib.photon_last_error.restype = c_cp

    lib.photon_scene_create.argtypes = []
    lib.photon_scene_create.restype = c_vp

    lib.photon_scene_destroy.argtypes = [c_vp]
    lib.photon_scene_destroy.restype = None

    lib.photon_scene_load_file.argtypes = [c_vp, c_cp]
    lib.photon_scene_load_file.restype = c_i

    lib.photon_scene_add_sphere.argtypes = [c_vp, c_f, c_f, c_f, c_f, c_f, c_f, c_f, c_f, c_f]
    lib.photon_scene_add_sphere.restype = c_i

    lib.photon_scene_add_plane.argtypes = [c_vp, c_f, c_f, c_f, c_f, c_f, c_f, c_f]
    lib.photon_scene_add_plane.restype = c_i

    lib.photon_scene_add_area_light.argtypes = [
        c_vp,
        c_f, c_f, c_f,
        c_f, c_f, c_f,
        c_f, c_f, c_f,
        c_f, c_f, c_f,
        c_i,
    ]
    lib.photon_scene_add_area_light.restype = c_i

    lib.photon_scene_set_environment.argtypes = [c_vp, c_f, c_f, c_f, c_f]
    lib.photon_scene_set_environment.restype = c_i

    lib.photon_scene_set_environment_hdr.argtypes = [c_vp, c_cp, c_f, c_f]
    lib.photon_scene_set_environment_hdr.restype = c_i

    lib.photon_scene_set_camera.argtypes = [c_vp, c_f, c_f, c_f, c_f, c_f, c_f, c_f, c_f, c_f, c_f]
    lib.photon_scene_set_camera.restype = c_i

    lib.photon_render_to_png.argtypes = [c_vp, c_cp, c_i, c_i, c_i, c_i, c_f, c_i]
    lib.photon_render_to_png.restype = c_i

    lib.photon_render_to_exr.argtypes = [c_vp, c_cp, c_i, c_i, c_i, c_i, c_i]
    lib.photon_render_to_exr.restype = c_i

    lib.photon_render_to_rgb_buffer.argtypes = [
        c_vp, c_i, c_i, c_i, c_i, c_f, c_i, ctypes.POINTER(c_f)
    ]
    lib.photon_render_to_rgb_buffer.restype = c_i

    return lib


_LIB: Optional[ctypes.CDLL] = None


def _get_lib(lib_path: Optional[str] = None) -> ctypes.CDLL:
    global _LIB
    if _LIB is None or lib_path is not None:
        _LIB = _load_library(lib_path)
    return _LIB


def version(lib_path: Optional[str] = None) -> str:
    lib = _get_lib(lib_path)
    return lib.photon_version().decode("utf-8")


class Scene:
    """PhotonEngine sahne tutamacı (with deyimiyle otomatik serbest bırakılır)."""

    def __init__(self, lib_path: Optional[str] = None) -> None:
        self._lib = _get_lib(lib_path)
        self._handle = self._lib.photon_scene_create()
        if not self._handle:
            raise PhotonError(self._last_error() or "photon_scene_create başarısız")

    def _last_error(self) -> str:
        raw = self._lib.photon_last_error()
        return raw.decode("utf-8", errors="replace") if raw else ""

    def _check(self, ok: int) -> None:
        if not ok:
            raise PhotonError(self._last_error() or "PhotonEngine çağrısı başarısız")

    def close(self) -> None:
        if getattr(self, "_handle", None):
            self._lib.photon_scene_destroy(self._handle)
            self._handle = None

    def __del__(self) -> None:
        self.close()

    def __enter__(self) -> "Scene":
        return self

    def __exit__(self, exc_type, exc_val, exc_tb) -> None:
        self.close()

    def load_file(self, path: str) -> None:
        self._check(self._lib.photon_scene_load_file(self._handle, path.encode("utf-8")))

    def add_sphere(
        self,
        center: Tuple[float, float, float],
        radius: float,
        color: Tuple[float, float, float] = (0.8, 0.8, 0.8),
        metallic: float = 0.0,
        roughness: float = 0.4,
    ) -> None:
        self._check(
            self._lib.photon_scene_add_sphere(
                self._handle,
                center[0], center[1], center[2], radius,
                color[0], color[1], color[2],
                metallic, roughness,
            )
        )

    def add_plane(
        self,
        y: float = 0.0,
        half_size: float = 10.0,
        color: Tuple[float, float, float] = (0.5, 0.5, 0.5),
        metallic: float = 0.0,
        roughness: float = 0.8,
    ) -> None:
        self._check(
            self._lib.photon_scene_add_plane(
                self._handle, y, half_size, color[0], color[1], color[2], metallic, roughness
            )
        )

    def add_area_light(
        self,
        position: Tuple[float, float, float],
        u: Tuple[float, float, float],
        v: Tuple[float, float, float],
        radiance: Tuple[float, float, float] = (10.0, 10.0, 10.0),
        two_sided: bool = True,
    ) -> None:
        self._check(
            self._lib.photon_scene_add_area_light(
                self._handle,
                position[0], position[1], position[2],
                u[0], u[1], u[2],
                v[0], v[1], v[2],
                radiance[0], radiance[1], radiance[2],
                1 if two_sided else 0,
            )
        )

    def set_environment(
        self,
        color: Tuple[float, float, float] = (0.5, 0.6, 0.8),
        intensity: float = 1.0,
    ) -> None:
        self._check(
            self._lib.photon_scene_set_environment(
                self._handle, color[0], color[1], color[2], intensity
            )
        )

    def set_environment_hdr(
        self,
        hdr_path: str,
        rotation_deg: float = 0.0,
        intensity: float = 1.0,
    ) -> None:
        self._check(
            self._lib.photon_scene_set_environment_hdr(
                self._handle, hdr_path.encode("utf-8"), rotation_deg, intensity
            )
        )

    def set_camera(
        self,
        eye: Tuple[float, float, float],
        target: Tuple[float, float, float],
        up: Tuple[float, float, float] = (0.0, 1.0, 0.0),
        fov_deg: float = 45.0,
    ) -> None:
        self._check(
            self._lib.photon_scene_set_camera(
                self._handle,
                eye[0], eye[1], eye[2],
                target[0], target[1], target[2],
                up[0], up[1], up[2],
                fov_deg,
            )
        )

    def render_png(
        self,
        path: str,
        width: int = 256,
        height: int = 256,
        spp: int = 16,
        max_bounces: int = 4,
        exposure: float = 0.0,
        denoise: bool = False,
    ) -> None:
        self._check(
            self._lib.photon_render_to_png(
                self._handle,
                path.encode("utf-8"),
                width, height, spp, max_bounces, exposure, 1 if denoise else 0,
            )
        )

    def render_exr(
        self,
        path: str,
        width: int = 256,
        height: int = 256,
        spp: int = 16,
        max_bounces: int = 4,
        denoise: bool = False,
    ) -> None:
        self._check(
            self._lib.photon_render_to_exr(
                self._handle,
                path.encode("utf-8"),
                width, height, spp, max_bounces, 1 if denoise else 0,
            )
        )

    def render_rgb(
        self,
        width: int = 256,
        height: int = 256,
        spp: int = 16,
        max_bounces: int = 4,
        exposure: float = 0.0,
        denoise: bool = False,
    ) -> List[float]:
        buf_type = ctypes.c_float * (width * height * 3)
        buf = buf_type()
        self._check(
            self._lib.photon_render_to_rgb_buffer(
                self._handle,
                width, height, spp, max_bounces, exposure, 1 if denoise else 0, buf
            )
        )
        return list(buf)
