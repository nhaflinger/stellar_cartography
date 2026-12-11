"""The ChArUco calibration board: a chessboard with ArUco markers in its white squares, so each corner
is identified even when the board is partly hidden. Board coordinates: metres, origin at the top-left
corner of the printed pattern, x right, y down (OpenCV's)."""

from __future__ import annotations

from dataclasses import dataclass

import cv2
import numpy as np


@dataclass
class Board:
    squares_x: int = 12
    squares_y: int = 9
    square: float = 0.048        # metres
    marker: float = 0.036
    dictionary: str = "DICT_5X5_100"

    @property
    def width(self) -> float:
        return self.squares_x * self.square

    @property
    def height(self) -> float:
        return self.squares_y * self.square

    def cv(self) -> cv2.aruco.CharucoBoard:
        d = cv2.aruco.getPredefinedDictionary(getattr(cv2.aruco, self.dictionary))
        return cv2.aruco.CharucoBoard((self.squares_x, self.squares_y), self.square, self.marker, d)

    def image(self, pixels_per_square: int = 200) -> np.ndarray:
        """The printed pattern, exactly the board's size (no margin)."""
        return self.cv().generateImage((self.squares_x * pixels_per_square, self.squares_y * pixels_per_square),
                                       marginSize=0)

    def corners(self) -> np.ndarray:
        """Inner chessboard corners in board coordinates (N x 3), indexed by ChArUco corner id."""
        return np.asarray(self.cv().getChessboardCorners(), np.float64)

    def detect(self, image: np.ndarray) -> tuple[np.ndarray, np.ndarray]:
        """Corner ids (N) and their pixel positions (N x 2) in an 8-bit image."""
        det = cv2.aruco.CharucoDetector(self.cv())
        cc, ci, _, _ = det.detectBoard(image)
        if ci is None or len(ci) == 0:
            return np.zeros(0, int), np.zeros((0, 2))
        return np.ravel(ci).astype(int), np.reshape(cc, (-1, 2)).astype(np.float64)

    def to_dict(self) -> dict:
        return {"squares_x": self.squares_x, "squares_y": self.squares_y, "square": self.square,
                "marker": self.marker, "dictionary": self.dictionary}

    @staticmethod
    def from_dict(d: dict) -> "Board":
        return Board(int(d["squares_x"]), int(d["squares_y"]), float(d["square"]), float(d["marker"]), d["dictionary"])
