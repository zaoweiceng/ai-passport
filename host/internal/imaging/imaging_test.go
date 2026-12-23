package imaging

import (
	"bytes"
	"image"
	"image/color"
	"image/png"
	"testing"

	"passport-dash/internal/model"
)

func encodePNG(t *testing.T, img image.Image) []byte {
	t.Helper()
	var buf bytes.Buffer
	if err := png.Encode(&buf, img); err != nil {
		t.Fatalf("png encode: %v", err)
	}
	return buf.Bytes()
}

func opaque(w, h int) image.Image {
	img := image.NewNRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			img.SetNRGBA(x, y, color.NRGBA{R: uint8(x * 3), G: uint8(y * 3), B: 120, A: 255})
		}
	}
	return img
}

func translucent(w, h int) image.Image {
	img := image.NewNRGBA(image.Rect(0, 0, w, h))
	for y := 0; y < h; y++ {
		for x := 0; x < w; x++ {
			img.SetNRGBA(x, y, color.NRGBA{R: 255, G: 80, B: 0, A: uint8(40 + x)})
		}
	}
	return img
}

func TestDecodePNG(t *testing.T) {
	raw := encodePNG(t, opaque(8, 6))
	img, format, err := Decode(raw)
	if err != nil {
		t.Fatalf("decode: %v", err)
	}
	if format != "png" || img.Bounds().Dx() != 8 || img.Bounds().Dy() != 6 {
		t.Fatalf("unexpected decode result: format=%s bounds=%v", format, img.Bounds())
	}
	if _, _, err := Decode([]byte("not an image")); err == nil {
		t.Fatal("expected error for invalid data")
	}
}

func TestConvertOpaqueUsesRGB565(t *testing.T) {
	res, err := Convert(opaque(32, 24), model.MaxAssetDim)
	if err != nil {
		t.Fatalf("convert: %v", err)
	}
	if res.W != 32 || res.H != 24 || res.Fmt != 0 {
		t.Fatalf("unexpected result: %+v", res)
	}
	if len(res.Data) != 32*24*2 {
		t.Fatalf("size = %d, want %d", len(res.Data), 32*24*2)
	}
	up := &model.AssetUpload{ID: "a", W: res.W, H: res.H, Fmt: res.Fmt, Data: res.Data}
	if err := up.Validate(); err != nil {
		t.Fatalf("converted asset rejected by model: %v", err)
	}
}

func TestConvertAlphaUsesRGB565A8(t *testing.T) {
	res, err := Convert(translucent(20, 10), model.MaxAssetDim)
	if err != nil {
		t.Fatalf("convert: %v", err)
	}
	if res.Fmt != 1 || res.W != 20 || res.H != 10 {
		t.Fatalf("unexpected result: %+v", res)
	}
	if len(res.Data) != 20*10*3 {
		t.Fatalf("size = %d, want %d", len(res.Data), 20*10*3)
	}
}

func TestConvertScalesDownAndFitsLimits(t *testing.T) {
	res, err := Convert(opaque(640, 480), 160)
	if err != nil {
		t.Fatalf("convert: %v", err)
	}
	if res.W != 160 || res.H != 120 {
		t.Fatalf("scaled to %dx%d, want 160x120", res.W, res.H)
	}
	// Transparent max-size images exceed the 65472-byte limit and must shrink.
	res, err = Convert(translucent(200, 200), model.MaxAssetDim)
	if err != nil {
		t.Fatalf("convert alpha big: %v", err)
	}
	if res.W > model.MaxAssetDim || res.H > model.MaxAssetDim {
		t.Fatalf("dimension above limit: %dx%d", res.W, res.H)
	}
	if len(res.Data) > model.MaxAssetBytes {
		t.Fatalf("byte size %d above limit %d", len(res.Data), model.MaxAssetBytes)
	}
	up := &model.AssetUpload{ID: "a", W: res.W, H: res.H, Fmt: res.Fmt, Data: res.Data}
	if err := up.Validate(); err != nil {
		t.Fatalf("converted asset rejected: %v", err)
	}
}

func TestRenderPNG(t *testing.T) {
	out, err := RenderPNG(opaque(40, 30), 24, 18)
	if err != nil {
		t.Fatalf("render: %v", err)
	}
	img, err := png.Decode(bytes.NewReader(out))
	if err != nil {
		t.Fatalf("decode preview: %v", err)
	}
	if img.Bounds().Dx() != 24 || img.Bounds().Dy() != 18 {
		t.Fatalf("preview bounds = %v", img.Bounds())
	}
}
