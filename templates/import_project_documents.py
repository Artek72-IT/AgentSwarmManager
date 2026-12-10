import base64
import hashlib
import json
import os
from pathlib import Path
import stat
import subprocess
import sys
import tempfile
import xml.etree.ElementTree as ET
import zipfile


ARCHIVE = "OriginalDocuments"
MAX_TEXT_BYTES = 16 * 1024 * 1024
WORD_NAMESPACES = (
    "http://schemas.openxmlformats.org/wordprocessingml/2006/main",
    "http://purl.oclc.org/ooxml/wordprocessingml/main",
)


def reparse_point(path):
    info = path.lstat()
    return stat.S_ISLNK(info.st_mode) or bool(
        getattr(info, "st_file_attributes", 0) & stat.FILE_ATTRIBUTE_REPARSE_POINT
    )


def safe_directory(path):
    path.mkdir(exist_ok=True)
    if reparse_point(path) or not path.is_dir():
        raise ValueError(f"Cartella non utilizzabile: {path.name}")


def word_text(source):
    with zipfile.ZipFile(source) as archive:
        part = archive.getinfo("word/document.xml")
        if part.file_size > 32 * 1024 * 1024:
            raise ValueError("Il corpo del documento Word supera 32 MiB")
        body_xml = ET.fromstring(archive.read(part))
    for namespace in WORD_NAMESPACES:
        tag = "{" + namespace + "}"
        body = body_xml.find(tag + "body")
        if body is not None:
            break
    else:
        raise ValueError("Corpo del documento Word assente")

    def paragraph_text(paragraph):
        pieces = []
        for element in paragraph.iter():
            if element.tag == tag + "t":
                pieces.append(element.text or "")
            elif element.tag == tag + "tab":
                pieces.append("\t")
            elif element.tag in (tag + "br", tag + "cr"):
                pieces.append("\n")
        return "".join(pieces)

    def blocks(parent):
        for element in parent:
            if element.tag == tag + "p":
                yield paragraph_text(element)
            elif element.tag == tag + "tr":
                yield "\t".join(" / ".join(blocks(cell)) for cell in element if cell.tag == tag + "tc")
            else:
                yield from blocks(element)

    return "\n".join(blocks(body)), []


def pdf_text(source, recognize=None, dpi=250, page_progress=None):
    try:
        import pymupdf
    except ImportError as error:
        raise ValueError("Installare PyMuPDF nell'interprete Python usato dal Manager") from error

    pages = []
    empty_pages = []
    extracted_bytes = 0
    with pymupdf.open(source) as document:
        if document.needs_pass:
            raise ValueError("PDF protetto da password")
        for number, page in enumerate(document, start=1):
            text = page.get_text(sort=True).strip()
            if page_progress:
                page_progress(number, len(document), not text and recognize is not None)
            if not text and recognize is not None:
                try:
                    image = page.get_pixmap(dpi=dpi, alpha=False).tobytes("png")
                    text = recognize(image)
                except Exception as error:
                    raise ValueError(f"Pagina {number}: {error}") from error
            if not text:
                empty_pages.append(number)
                text = "[Nessun testo estraibile in questa pagina]"
            page_text = f"--- Pagina PDF {number} ---\n{text}"
            extracted_bytes += len(page_text.encode("utf-8")) + 2
            if extracted_bytes > MAX_TEXT_BYTES:
                raise ValueError("Il testo estratto supera 16 MiB")
            pages.append(page_text)
    if len(empty_pages) == len(pages):
        raise ValueError("Nessun testo estraibile. Il PDF potrebbe richiedere OCR")
    notices = [f"Pagine senza testo estraibile: {len(empty_pages)}"] if empty_pages else []
    return "\n\n".join(pages), notices


def available_destination(source, archive_dir, text_bytes):
    for number in range(1, 10001):
        filename = source.name if number == 1 else f"{source.stem}-{number}{source.suffix}"
        original = archive_dir / filename
        text = source.with_name(filename + ".txt")
        if os.path.lexists(original):
            continue
        if not os.path.lexists(text):
            return text, original, False
        # A previous import may have stopped between saving text and moving the original.
        if not reparse_point(text) and text.is_file() and text.stat().st_size == len(text_bytes):
            if text.read_bytes() == text_bytes:
                return text, original, True
    raise ValueError("Nessun nome libero per testo e originale")


# Write the extracted text before moving the original so a later import can recover a partial conversion.
def convert(source, root, page_progress=None):
    if source.suffix.lower() == ".doc":
        raise ValueError("Formato Word .doc non supportato. Salvare come .docx")
    before = source.stat()
    if source.suffix.lower() == ".pdf":
        extracted, notices = pdf_text(source, page_progress=page_progress)
    else:
        extracted, notices = word_text(source)
    extracted = extracted.replace("\x00", "\ufffd").strip()
    if not extracted:
        raise ValueError("Il documento non contiene testo estraibile")
    content = (extracted + "\n").encode("utf-8")
    if len(content) > MAX_TEXT_BYTES:
        raise ValueError("Il testo estratto supera 16 MiB")

    archive_dir = root / ARCHIVE
    safe_directory(archive_dir)
    for component in source.relative_to(root).parts[:-1]:
        archive_dir /= component
        safe_directory(archive_dir)
    text, original, already_saved = available_destination(source, archive_dir, content)
    if not already_saved:
        temp_path = None
        try:
            with tempfile.NamedTemporaryFile(dir=source.parent, suffix=".asm-import", delete=False) as temp:
                temp_path = Path(temp.name)
                temp.write(content)
                temp.flush()
                os.fsync(temp.fileno())
            os.rename(temp_path, text)  # On Windows, fails if the destination now exists.
        finally:
            if temp_path is not None:
                temp_path.unlink(missing_ok=True)
    try:
        after = source.stat()
        if reparse_point(source) or (before.st_size, before.st_mtime_ns, before.st_ino) != (
            after.st_size, after.st_mtime_ns, after.st_ino
        ):
            raise ValueError("Il documento è cambiato durante la conversione")
        os.rename(source, original)
    except Exception:
        if not already_saved and not reparse_point(text) and text.read_bytes() == content:
            text.unlink()
        raise
    return text.relative_to(root).as_posix(), original.relative_to(root).as_posix(), notices


def document_files(root, extensions):
    for folder, directories, files in os.walk(root, followlinks=False):
        directory = Path(folder)
        directories[:] = sorted(name for name in directories
                                if name.casefold() not in (ARCHIVE.casefold(), ".git", ".obsidian")
                                and not reparse_point(directory / name))
        for name in sorted(files, key=str.casefold):
            source = directory / name
            if source.suffix.lower() in extensions and not name.startswith("~$") and not reparse_point(source):
                if source.is_file():
                    yield source


def report_progress(stage, source, completed, total, page=None):
    status = {"stage": stage, "source": source, "completed": completed, "total": total}
    if page is not None:
        number, page_count, needs_ocr = page
        status.update({"page": number, "pages": page_count, "recognizing": needs_ocr})
    print(json.dumps({"progress": status}), flush=True)


def main(root):
    if not root.is_dir() or reparse_point(root):
        raise ValueError("Cartella ProjectDocuments non utilizzabile")
    converted = failed = 0
    sources = list(document_files(root, (".pdf", ".docx", ".doc")))
    for completed, source in enumerate(sources):
        label = "ProjectDocuments/" + source.relative_to(root).as_posix()
        report_progress("conversion", label, completed, len(sources))
        try:
            def page_progress(number, page_count, needs_ocr):
                report_progress("conversion", label, completed, len(sources), (number, page_count, needs_ocr))

            text, original, notices = convert(source, root, page_progress)
            converted += 1
            print(json.dumps({"text": text, "original": original, "notices": notices}), flush=True)
        except Exception as error:
            failed += 1
            print(json.dumps({"source": label, "error": str(error)}), flush=True)
    print(json.dumps({"converted": converted, "failed": failed}), flush=True)


def recognize_image(image, options):
    if options["provider"] == "local":
        if not options["tesseract"]:
            raise ValueError("Configurare il percorso di tesseract.exe nelle impostazioni OCR")
        with tempfile.TemporaryDirectory() as work:
            path = Path(work) / "page.png"
            path.write_bytes(image)
            result = subprocess.run(
                [options["tesseract"], str(path), "stdout", "-l", options["languages"]],
                capture_output=True, timeout=120, creationflags=getattr(subprocess, "CREATE_NO_WINDOW", 0),
            )
        if result.returncode:
            raise ValueError(result.stderr.decode("utf-8", errors="replace").strip() or "Tesseract non riuscito")
        text = result.stdout.decode("utf-8")
    else:
        if len(image) > 20 * 1024 * 1024:
            raise ValueError("Immagine OCR oltre il limite di 20 MiB")
        print(json.dumps({"ocr_image": base64.b64encode(image).decode("ascii")}), flush=True)
        response = json.loads(sys.stdin.readline())
        if response.get("error"):
            raise ValueError(response["error"])
        text = response.get("text", "")
    text = text.replace("\x00", "\ufffd").strip()
    if not text:
        raise ValueError("OCR senza testo utile")
    return text


def sha256_file(path):
    with path.open("rb") as stream:
        return hashlib.file_digest(stream, "sha256").hexdigest()


def atomic_write(path, content, replace=False):
    temp_path = None
    try:
        with tempfile.NamedTemporaryFile(dir=path.parent, suffix=".asm-import", delete=False) as temp:
            temp_path = Path(temp.name)
            temp.write(content)
            temp.flush()
            os.fsync(temp.fileno())
        (os.replace if replace else os.rename)(temp_path, path)
    finally:
        if temp_path is not None:
            temp_path.unlink(missing_ok=True)


def image_png(source):
    import pymupdf
    with pymupdf.open(source) as image:
        return image[0].get_pixmap(alpha=False).tobytes("png")


def output_for_ocr(source, folder, previous):
    old_name = previous.get("output", "")
    if old_name and Path(old_name).name == old_name:
        old_path = folder / old_name
        if not os.path.lexists(old_path):
            return old_path, False
        if not reparse_point(old_path) and old_path.is_file() and sha256_file(old_path) == previous.get("output_sha"):
            return old_path, True
    for number in range(1, 10001):
        suffix = "" if number == 1 else f"-{number}"
        path = folder / f"{source.stem}{suffix}{source.suffix}.ocr.txt"
        if not os.path.lexists(path):
            return path, False
    raise ValueError("Nessun nome libero per il testo OCR")


# Track input fingerprints and output paths so unchanged OCR inputs can reuse prior work.
def ocr_documents(input_dir, output_dir, options):
    safe_directory(input_dir)
    safe_directory(output_dir)
    receipt = input_dir / ".asm-ocr.json"
    records = {}
    if os.path.lexists(receipt):
        if reparse_point(receipt) or not receipt.is_file() or receipt.stat().st_size > 16 * 1024 * 1024:
            raise ValueError("Registro OCR non utilizzabile")
        records = json.loads(receipt.read_text(encoding="utf-8"))
    sources = list(document_files(input_dir, (".pdf", ".png", ".jpg", ".jpeg", ".webp", ".bmp", ".docx")))
    for completed, source in enumerate(sources):
        relative = source.relative_to(input_dir)
        label = relative.as_posix()
        display = "OCRFiles/" + label
        report_progress("ocr", display, completed, len(sources))
        try:
            target = output_dir
            for component in relative.parts[:-1]:
                target /= component
                safe_directory(target)
            digest = sha256_file(source)
            previous = records.get(label, {})
            old_name = previous.get("output", "")
            if old_name and Path(old_name).name == old_name and previous.get("source_sha") == digest:
                old_output = target / old_name
                if old_output.is_file() and not reparse_point(old_output):
                    print(json.dumps({"ocr_text": old_output.relative_to(output_dir).as_posix(),
                                      "ocr_source": label, "unchanged": True}), flush=True)
                    continue
            output, replace = output_for_ocr(source, target, previous)
            def recognize(image):
                return recognize_image(image, options)

            def page_progress(number, page_count, needs_ocr):
                report_progress("ocr", display, completed, len(sources), (number, page_count, needs_ocr))

            suffix = source.suffix.lower()
            if suffix == ".pdf":
                text, _ = pdf_text(source, recognize, options["dpi"], page_progress)
            elif suffix == ".docx":
                text, _ = word_text(source)
            else:
                report_progress("ocr", display, completed, len(sources), (1, 1, True))
                text = recognize(image_png(source))
            content = (text.replace("\x00", "\ufffd").strip() + "\n").encode("utf-8")
            if not content.strip() or len(content) > MAX_TEXT_BYTES:
                raise ValueError("Testo OCR vuoto oppure oltre 16 MiB")
            if reparse_point(source) or sha256_file(source) != digest:
                raise ValueError("Il documento è cambiato durante l'OCR")
            if replace:
                output, replace = output_for_ocr(source, target, previous)
            atomic_write(output, content, replace)
            records[label] = {"output": output.name, "source_sha": digest,
                              "output_sha": hashlib.sha256(content).hexdigest()}
            atomic_write(receipt, json.dumps(records, ensure_ascii=False).encode("utf-8"), True)
            print(json.dumps({"ocr_text": output.relative_to(output_dir).as_posix(), "ocr_source": label}), flush=True)
        except Exception as error:
            print(json.dumps({"source": display, "error": str(error)}), flush=True)


if __name__ == "__main__":
    root = Path(sys.argv[1])
    if len(sys.argv) == 2:
        main(root)
    else:
        settings = json.loads(sys.stdin.readline())
        if settings.get("image"):
            try:
                print(json.dumps({"ocr_test": recognize_image(base64.b64decode(settings["image"]), settings)}), flush=True)
            except Exception as error:
                print(json.dumps({"source": "Prova OCR", "error": str(error)}), flush=True)
        else:
            if settings.get("native"):
                main(root)
            if settings.get("provider"):
                ocr_documents(root.parent / "OCRFiles", root, settings)
