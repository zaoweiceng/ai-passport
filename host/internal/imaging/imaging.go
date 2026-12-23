// Package imaging converts uploaded images into the device sticker formats.
package imaging

import (
	"bytes"
	"fmt"
	"image"
	_ "image/gif"
	_ "image/jpeg"
	"image/png"

	xdraw "golang.org/x/image/draw"

	"passport-dash/internal/model"
)

// Result is a converted sticker ready for UploadAsset.
type Result struct {
	W    int
	H    int
	Fmt  int // 0 RGB565, 1 RGB565A8
	Data []byte
}

// Decode decodes PNG/JPEG/GIF image bytes.
func Decode(data []byte) (image.Image, string, error) {
	img, format, err := image.Decode(bytes.NewReader(data))
	if err != nil {
		return nil, "", fmt.Errorf("图片解析失败（支持 PNG/JPEG/GIF）: %w", err)
	}
	return img, format, nil
}

// Convert scales img to fit maxDim (keeping aspect ratio) and encodes it to
// RGB565 or RGB565A8 within the firmware asset limits.
func Convert(img image.Image, maxDim int) (*Result, error) {
	b := img.Bounds()
	w, h := b.Dx(), b.Dy()
	if w <= 0 || h <= 0 {
		return nil, fmt.Errorf("图片尺寸无效")
	}
	if maxDim > 0 && (w > maxDim || h > maxDim) {
		if w >= h {
			h = h * maxDim / w
			w = maxDim
		} else {
			w = w * maxDim / h
			h = maxDim
		}
		if w < 1 {
			w = 1
		}
		if h < 1 {
			h = 1
		}
	}
	hasAlpha := true
	if op, ok := img.(interface{ Opaque() bool }); ok {
		hasAlpha = !op.Opaque()
	}
	bpp := 2
	if hasAlpha {
		bpp = 3
	}
	for w*h*bpp > model.MaxAssetBytes {
		w = w * 9 / 10
		h = h * 9 / 10
		if w < 1 || h < 1 {
			return nil, fmt.Errorf("图片过大，无法在 %d 字节限制内编码，请缩小尺寸", model.MaxAssetBytes)
		}
	}
	// Draw into NRGBA so pixel values are non-premultiplied and easy to read.
	dst := image.NewNRGBA(image.Rect(0, 0, w, h))
	xdraw.CatmullRom.Scale(dst, dst.Bounds(), img, b, xdraw.Src, nil)

	out := make([]byte, 0, w*h*bpp)
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			c := dst.NRGBAAt(x, y)
			R := uint16(c.R)
			G := uint16(c.G)
			B := uint16(c.B)
			px := (R&0xF8)<<8 | (G&0xFC)<<3 | (B >> 3)
			out = append(out, byte(px), byte(px>>8))
		}
	}
	if hasAlpha {
		for y := 0; y < h; y++ {
			for x := 0; x < w; x++ {
				out = append(out, dst.NRGBAAt(x, y).A)
			}
		}
	}
	fmtCode := 0
	if hasAlpha {
		fmtCode = 1
	}
	res := &Result{W: w, H: h, Fmt: fmtCode, Data: out}
	up := model.AssetUpload{ID: "preview", W: w, H: h, Fmt: fmtCode, Data: out}
	if err := up.Validate(); err != nil {
		return nil, err
	}
	return res, nil
}

// RenderPNG scales img to w x h and encodes it as PNG for browser previews.
func RenderPNG(img image.Image, w, h int) ([]byte, error) {
	dst := image.NewNRGBA(image.Rect(0, 0, w, h))
	xdraw.CatmullRom.Scale(dst, dst.Bounds(), img, img.Bounds(), xdraw.Src, nil)
	var buf bytes.Buffer
	if err := png.Encode(&buf, dst); err != nil {
		return nil, err
	}
	return buf.Bytes(), nil
}
