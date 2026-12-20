"""Exercise FileManager's native edit sheet on a 390×844 iOS display."""

from PIL import ImageChops


def exercise_editor(app, document, record, reactivate):
    def frame():
        return app.client_image().resize((390, 844))

    def contrast(image, box):
        low, high = image.crop(box).convert("L").getextrema()
        return high - low

    def listing():
        image = frame()
        return (contrast(image, (340, 6, 380, 36)) > 80
                and contrast(image, (50, 55, 170, 100)) > 80
                and contrast(image, (12, 113, 120, 133)) < 40)

    def sheet(image):
        return (contrast(image, (330, 57, 380, 80)) > 80
                and contrast(image, (12, 110, 48, 134)) > 80)

    def caret():
        red, _, blue = frame().crop((47, 110, 55, 136)).split()
        return ImageChops.subtract(blue, red).getextrema()[1] > 80

    def click(x, y):
        app.click(x / 390, y / 844)
        # Wait for UIKit's follow-up frames before targeting the new sheet.
        app.marker(b"pointer up")
        app.marker(b"frame submitted")
        for _ in range(2):
            app.marker(b"idle frame submitted after input")

    def check_file(expected):
        actual = document.read_bytes()
        if actual != expected:
            raise AssertionError(f"{document}: expected {expected!r}, got {actual!r}")

    seed = b"Start"
    # The four inserted characters occupy this strip, excluding the caret.
    inserted = (57, 110, 106, 135)
    check_file(seed)
    app.wait(listing, "FileManager document list", 30)
    for action, text in (("cancel", "取消保存"), ("save", "中文测试")):
        click(112, 74)
        app.wait(lambda: sheet(frame()), "open document", 30)
        if contrast(frame(), inserted) >= 50:
            raise AssertionError("unexpected text after the original document contents")
        click(160, 125)
        app.wait(caret, "focus text editor", 30)
        app.post(0x10D)  # WM_IME_STARTCOMPOSITION
        for character in text:
            app.post(0x286, ord(character), 1)  # WM_IME_CHAR (committed UTF-16)
        app.post(0x10E)  # WM_IME_ENDCOMPOSITION
        app.wait(lambda: contrast(frame(), inserted) > 80, "display Chinese text", 30)
        edited = frame()
        record(f"editor-before-{action}", edited)
        if action == "cancel":
            reactivate()
            restored = frame()
            record("editor-restored", restored)
            if not sheet(restored) or restored.crop(inserted).tobytes() != edited.crop(inserted).tobytes():
                raise AssertionError("reactivation lost the edit sheet or its unsaved text")
        check_file(seed)
        click(43 if action == "cancel" else 351, 68)
        app.wait(listing, f"dismiss editor after {action}", 30)
        check_file(seed if action == "cancel" else seed + text.encode("utf-8"))
