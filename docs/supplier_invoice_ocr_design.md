# Supplier Invoices & Camera OCR — Design

> **Phase:** 5 — design only. No application code, schema, or protocol is changed by
> this document.
> **Goal:** define how the phone captures a paper supplier invoice, stores it
> safely, sends it to the PC, and hands it to the operator for review without
> ever letting an OCR guess become accounting truth.
> **Status:** waiting for owner approval. Phase 5 implementation does not start
> before this design is accepted.

---

## 0. Executive summary

| Decision | Recommendation |
|---|---|
| Capture | `QtMultimedia` `Camera` + `ImageCapture` in QML; no native camera code for v1 |
| Image storage | Private `AppDataLocation/supplier_invoices/`; relative filenames in SQLite |
| Image size | Downscale long edge to 1600–2048 px, JPEG quality ~80, target < 400 KB, hard cap 2 MB |
| Phone data model | New shared `supplier_invoices` table, one row per capture, `client_uuid` idempotency |
| OCR location | **Option B: PC-side OCR**, behind a replaceable engine interface |
| OCR auto-posting | Never. OCR only pre-fills a review screen; operator confirms |
| PC data model | Staging row in `supplier_invoices`; `purchases` only after review approval |
| Transport | JSON + base64 image, HMAC-SHA256 over the raw body, new `/api/supplier_invoices` |
| Status flow | Phone upload states locally; PC owns review states; phone pulls them back |
| Cloud OCR | Not used for v1 (cost, internet dependency, data leaves the shop) |

The phone remains useful offline for capture. It already depends on the PC for
products, occasions and sales reconciliation, so deferring OCR to the PC keeps
the phone APK small and the OCR logic easy to correct in one place.

---

## 1. Current state that this design must fit

### 1.1 Desktop purchase ledger

The PC already has the real accounting objects:

- `purchases` (`data/database.cpp:866`): supplier, invoice number, date,
  subtotal, VAT, total, paid amount, settlement method, add-to-stock flag, note,
  occasion, reversal link.
- `purchase_items` (`data/database.cpp:887`): product (nullable), description,
  quantity, unit, unit price, line total, unit kind, pieces received.
- `PurchaseService::recordPurchase` (`data/purchase_service.h`,
  `data/purchase_service.cpp`) writes the header, lines, stock, average cost and
  supplier payment in one transaction.

There is no image or OCR column on `purchases`. There is also a
`service_invoices` table (migration 20) for utility bills — it is unrelated and
must not be reused for supplier paper invoices.

### 1.2 Phone application

- The phone opens the same SQLite schema in `DatabaseMode::Device`
  (`apps/android/main.cpp`). Its data directory is
  `QStandardPaths::AppDataLocation`, already used for `mahali.sqlite`.
- `AndroidBackend` (`apps/android/android_backend.h/.cpp`) is the QML-facing C++
  surface. QML pages live under `apps/android/qml/` and are registered through
  `qt_add_qml_module` in `apps/android/CMakeLists.txt`.
- Current Android navigation is a five-tab `TabBar` in
  `apps/android/qml/main.qml`.
- The Android target currently links Quick, QuickControls2 and Sql. It does not
  yet link `Qt6::Multimedia`.
- Sync today is JSON over LAN: HMAC-SHA256 POSTs to `/api/sync`, read-only
  `GET` endpoints authenticated with a timestamped HMAC signature, and the wire
  contract in `docs/SYNC_PROTOCOL.md`.

### 1.3 Schema versioning

Schema migrations are append-only in `data/schema_migrations.cpp`; the current
version is 21 (`data/schema_migrations.h`). This design would become migration
22 and must also be represented in the fresh-install schema so both a new phone
and an upgraded PC/phone get the table.

---

## 2. Capture and local storage

### 2.1 Camera in QML

Add a dedicated `InvoiceCapturePage.qml` (or a full-screen dialog opened from
the invoices area) with:

- `import QtMultimedia`
- `Camera` with the rear camera as the default device and a camera selector if
  more than one exists.
- `VideoOutput` showing the live preview.
- `ImageCapture` with an explicit capture button, auto-focus/exposure left to
  the platform defaults, and optional flash control.
- Clear states: permission requested, camera starting, ready, capturing,
  captured preview, camera error, no camera available.

The page never saves the raw camera output into the final location directly.
`ImageCapture` writes a temporary file under the cache directory; QML then
passes that file URL to the C++ backend for orientation, compression and
storage. This keeps image processing out of QML/JavaScript.

Android needs the camera permission. Qt's camera plugin may declare part of the
manifest, but the implementation must verify it and add a runtime permission
request plus `android.permission.CAMERA` in the app manifest. If permission is
refused or no camera exists, offer "choose an image from files" so the workflow
still works on a tablet without a camera.

### 2.2 Where the image lives

Use private app data, never shared external storage:

```
<QStandardPaths::AppDataLocation>/supplier_invoices/<uuid>.jpg
<QStandardPaths::AppDataLocation>/supplier_invoices/thumbs/<uuid>.jpg   (optional)
```

- Store only the **relative** filename in `supplier_invoices.image_path`.
  The absolute root is resolved per device. This keeps a database backup usable
  after the app data folder moves, and avoids writing PC paths onto the phone.
- The same convention applies on the PC under the PC's own `AppDataLocation`.
- Filenames are generated locally (UUID), never supplied by the user or by the
  network. No original filename is trusted.
- Delete the camera cache file after the compressed copy is committed to the
  database. If the database write fails, delete the new file too so no orphan
  image accumulates.

### 2.3 Compression policy

The goal is legibility for OCR, not gallery quality.

1. Read with `QImageReader` and `setAutoTransform(true)` so phone orientation is
   baked into the pixels.
2. Downscale the longest edge to 1600 px by default, with 2048 px as a quality
   option for dense invoices.
3. Encode JPEG at quality 80 (75–85 range); strip EXIF and other metadata.
4. Reject a result above the hard cap (2 MB). If a first pass is too large,
   retry one step lower in quality/size before failing.
5. Record `image_sha256`, `image_bytes`, `image_width`, `image_height` and
   `image_mime = image/jpeg` next to the path.
6. Optionally write a 256 px thumbnail for the phone list. The OCR always uses
   the full compressed image.

This typically produces 150–400 KB, which keeps a base64 upload under roughly
550 KB and avoids both excessive LAN time and phone memory pressure. Keep the
original capture only until compression succeeds; there is no need to retain a
full-resolution copy on the phone.

### 2.4 Retention and cleanup

- Phone: keep the image until the capture is `approved`, `rejected`, or older
  than a configurable retention window (default 30 days). A rejected capture may
  be discarded after the operator sees the reason.
- PC: keep the image with the staging row for audit. Deleting a reviewed image
  is a separate, explicit owner action, not an automatic cleanup.
- Reclaim thumbnails first if storage is tight; never silently delete an image
  that is still queued for upload or waiting for review.

---

## 3. Data model

### 3.1 A new shared table: `supplier_invoices`

The table is **not** the purchase ledger. It is a capture/staging record whose
lifecycle ends when the operator either creates a real `purchases` row or
rejects the capture. Using a separate table means:

- OCR text, confidence, image paths and retry state never pollute purchase
  reports or supplier balances;
- a bad photo, an unclear supplier, or a half-read total can sit in a queue
  without ever looking like a recorded debt;
- the PC can audit the image next to the final purchase through a link, without
  changing the `purchases` table for v1.

It is distinct from `service_invoices`, which represents utility bills.

Proposed columns (same schema on phone and PC; each role uses the subset it
needs):

| Column | Type | Meaning |
|---|---|---|
| `id` | INTEGER PK AUTOINCREMENT | Local id on the phone; authoritative server id on the PC |
| `client_uuid` | TEXT UNIQUE NOT NULL | Idempotency key generated once when the photo is saved |
| `server_id` | INTEGER NOT NULL DEFAULT 0 | PC id, written on the phone after a successful upload |
| `device_id` | TEXT NOT NULL DEFAULT '' | Sending phone identity |
| `supplier_name` | TEXT NOT NULL DEFAULT '' | As read/typed; no FK on the phone |
| `supplier_id` | INTEGER NULL | Resolved PC supplier after review |
| `invoice_number` | TEXT NOT NULL DEFAULT '' | Supplier's paper invoice number |
| `invoice_date` | TEXT NULL | Business date on the invoice (ISO) |
| `subtotal_cents` | INTEGER NULL | Null means unknown until OCR/review |
| `vat_cents` | INTEGER NULL | Null means unknown |
| `total_cents` | INTEGER NULL | Null means unknown; never guessed into `purchases` |
| `currency` | TEXT NOT NULL DEFAULT 'DZD' | Reserved for future; one currency today |
| `image_path` | TEXT NOT NULL | Relative path under the device's invoice folder |
| `image_sha256` | TEXT NOT NULL | Lowercase hex of the compressed JPEG |
| `image_bytes` | INTEGER NOT NULL | Exact byte length |
| `image_width` | INTEGER NOT NULL DEFAULT 0 | Pixel width |
| `image_height` | INTEGER NOT NULL DEFAULT 0 | Pixel height |
| `image_mime` | TEXT NOT NULL DEFAULT 'image/jpeg' | Only JPEG accepted in v1 |
| `status` | TEXT NOT NULL DEFAULT 'captured' | Lifecycle state, see below |
| `ocr_text` | TEXT NOT NULL DEFAULT '' | Raw text produced by the PC |
| `ocr_confidence` | INTEGER NULL | 0–100 aggregate confidence, if the engine provides one |
| `ocr_engine` | TEXT NOT NULL DEFAULT '' | e.g. `tesseract-5`, for reproducibility |
| `ocr_lines_json` | TEXT NOT NULL DEFAULT '' | Structured candidate lines (quantity, price, totals) |
| `purchase_id` | INTEGER NULL | Set only after an approved review creates a purchase |
| `last_error` | TEXT NOT NULL DEFAULT '' | Last upload/OCR/review failure |
| `attempt_count` | INTEGER NOT NULL DEFAULT 0 | Upload or OCR retry counter |
| `created_at` | TEXT NOT NULL | Phone capture time |
| `updated_at` | TEXT NOT NULL | Last local change |
| `uploaded_at` | TEXT NULL | When the PC acknowledged the upload |
| `reviewed_at` | TEXT NULL | When the operator approved/rejected |
| `reviewed_by` | TEXT NOT NULL DEFAULT '' | PC user name |

Indexes: `client_uuid` unique, `server_id`, `status`, `purchase_id`,
`image_sha256`, and `(device_id, created_at)` for status pulls.

### 3.2 Status model

Phone-local upload states and PC review states share one column, but only one
side owns the current phase:

```
Phone:  captured -> queued -> uploading -> uploaded
                                  |            |
                                  +-> upload_failed (retryable)
                                  +-> upload_rejected (permanent, show reason)

PC:     received -> ocr_pending -> ocr_done -> needs_review
                                                 |        |
                                                 +-> approved
                                                 +-> rejected
                         (ocr_failed is retryable by the operator)
```

- Before upload the phone writes the phone states.
- The upload response and the periodic status pull replace the phone row with
  the PC state and, once approved, the `purchase_id`.
- A capture never jumps to `approved` locally. Only the PC can approve.
- `last_error` carries the human-readable reason for either a failed upload or
  a review rejection.

### 3.3 Relationship to `purchases`

The PC does **not** insert into `purchases` when the image arrives. It inserts
only when the operator clicks Approve on the review screen, and it does so
through `PurchaseService::recordPurchase` so stock, average cost, supplier
payment, reversal links and the occasion stamp all follow the existing rules.

On successful approval:

1. Create or select the supplier; `supplier_id` must be valid because
   `purchases.supplier_id` is required.
2. Build `PurchaseItem` rows from the reviewed lines. A line mapped to a product
   keeps its product id and participates in stock/average cost; an unmatched
   line may stay description-only with `productId = null` (the service already
   supports that and skips stock for it).
3. Fill `invoice_number`, `purchased_at` (invoice date), `vat_cents`, paid
   amount, method and `add_to_stock` from the review screen.
4. Call `recordPurchase`; on failure leave the staging row in `needs_review` and
   show the service error. Never write a partial purchase.
5. On success set `purchase_id`, `status = approved`, `reviewed_at/by`.

The staging row is the audit bridge: image + OCR text + final purchase id. A
future migration may add a `source_capture_id` column to `purchases` for direct
navigation, but v1 needs no change to the purchase schema.

Duplicate handling:

- `client_uuid` is authoritative for idempotent uploads.
- The same `image_sha256` under a different uuid is allowed but flagged as a
  possible duplicate in the review list.
- A reviewed purchase whose supplier + invoice number + date already exists is
  flagged before `recordPurchase`; the operator can still proceed if it is a
  legitimate second invoice with the same number.

---

## 4. OCR and processing

### 4.1 Option A — OCR on the phone (ML Kit / native)

The phone would call Google ML Kit Text Recognition (or another Android OCR
API) through a Kotlin/Java bridge and JNI, then parse the text locally.

**Pros**

- Works fully offline after the model is available.
- No upload needed before the operator sees a text suggestion.
- The image may never leave the phone if the app is used standalone.
- Lower latency for a single capture.

**Cons**

- Adds native Android code, JNI glue, Gradle dependencies and APK size.
- ML Kit is tied to Google Play services and the Android ecosystem; the same
  logic cannot be reused on the desktop.
- Arabic + French receipt/bill OCR still needs a parser and a correction UI.
- Every correction to OCR/parsing requires a new APK release.
- No benefit for the current app, which already needs the PC for products,
  offers, sales reconciliation and reports.

### 4.2 Option B — PC performs OCR (recommended)

The phone captures, compresses and uploads; the PC stores the image, runs OCR in
a worker, and places the result in a review queue.

**Pros**

- No APK bloat, no native/JNI code, no Play-services dependency.
- OCR engine can be Tesseract, PaddleOCR, Windows OCR or another tool, and can be
  upgraded independently of the phone.
- The PC is already the authoritative node for products, suppliers, purchases
  and reports; OCR output naturally lands next to the objects it must update.
- The shop LAN is local and private; invoice images do not leave the premises.
- Easier to bundle different language models and tune preprocessing per shop.

**Cons**

- OCR waits until the PC is reachable, which is acceptable because review is a
  desk task, not a checkout task.
- The PC needs an OCR runtime and trained data (an installer/packaging concern).
- CPU-heavy while a batch of invoices is processed; mitigate with a background
  worker and a queue.
- Image transfer consumes LAN bandwidth; compression keeps this small.

### 4.3 Option C — Cloud OCR (Google Vision, Document AI, etc.)

**Pros**

- Usually the highest raw accuracy, including difficult Arabic typography.
- Structured document APIs can return tables and key/value pairs directly.
- No local model or OCR runtime to maintain.

**Cons**

- Breaks the offline/local-first design; a dead internet line stops OCR.
- Recurring per-page cost and vendor account management.
- Supplier invoices and prices leave the shop, which is a privacy/commercial
  risk the rest of the product deliberately avoids.
- Credentials must be protected on the phone or PC; a stolen key can cost money.
- Vendor lock-in and changing quotas/pricing.

### 4.4 Recommendation

**Option B for v1.** The phone remains a capture device and the PC remains the
reviewer. Define an interface such as:

```
InvoiceOcrEngine::recognize(imagePath) -> {
    ok, error, engineName, text, confidence, lines[], keyValues{}
}
```

Implement the first backend with a local Tesseract 5 process using
`ara+fra+eng` trained data. Run it on a worker thread (or `QProcess` with a
timeout) so the HTTP server and UI never block. Keep the engine replaceable so a
future optional on-device pre-fill (Option A) or an opt-in cloud backend can be
added without changing the capture, storage or review layers.

Do **not** auto-create purchases from OCR. OCR generates a draft; the operator
is the only actor allowed to turn a draft into a `purchases` row.

### 4.5 OCR pipeline on the PC

1. Validate the image (magic bytes, JPEG decode, size, SHA-256).
2. Preprocess if configured: grayscale, contrast/adaptive threshold, deskew,
   crop margins. Keep the original for the review image.
3. Run OCR with a fixed language set and page-segmentation mode suited to
   invoices; impose a timeout and a maximum output size.
4. Normalise text: Arabic-Indic digits to ASCII, decimal comma/point, common
   currency symbols, whitespace, line order.
5. Parse candidates:
   - supplier name (top block / known supplier aliases),
   - invoice number and date,
   - subtotal, VAT, total,
   - table rows (`quantity x unit price = line total`).
6. Match products by exact barcode first, then normalised name; match suppliers
   by normalised name or alias. Leave low-confidence matches unselected.
7. Store raw text, engine name and structured candidates. Set
   `needs_review` (or `ocr_failed` with an error).
8. Show confidence and the raw text in the review UI so the operator can verify
   Arabic numerals, similar-looking names and decimal separators.

Manual review is mandatory. Arabic invoice OCR is good enough to save typing,
not good enough to trust blindly.

---

## 5. Sync protocol

### 5.1 Transport choice: base64 JSON vs multipart

| Option | Pros | Cons | Verdict |
|---|---|---|---|
| **Base64 in JSON** | Same HMAC-over-raw-body contract as today; no new parser; easy idempotency/error JSON; one request | ~33% overhead; whole image in memory; not resumable | **v1** |
| Multipart form data | Native binary, no base64 bloat; standard HTTP | `QHttpServer` exposes raw body, so the server must parse boundaries; signing a body generated by `QHttpMultiPart` is awkward; more failure modes | Later if volume grows |
| Two-phase JSON metadata + raw `PUT` image | Best bandwidth, resumable, can stream to disk | Extra endpoint/state, upload token, orphan cleanup | Future optimisation |

With a 400 KB compressed JPEG, base64 is about 533 KB. That is a small LAN
request and keeps the existing authentication model intact. The implementation
must enforce a hard maximum on the encoded body and reject anything larger with
a clear error.

### 5.2 New endpoint: `POST /api/supplier_invoices`

Headers:

- `Content-Type: application/json`
- `X-Mahali-Signature: <lowercase hex HMAC-SHA256 of the raw request body>`
- `X-Mahali-Key` has been removed everywhere; this POST uses the same
  body HMAC as `/api/sync`, and reads use the timestamped GET signature.

Request body (all cents fields as decimal strings, following the existing
integer-as-string rule):

```json
{
  "clientUuid": "5b0d6f5e-2b9c-4f7a-9d2e-6f8f9a1c2d3e",
  "deviceId": "phone-7f3a",
  "supplierName": "SARL Exemple",
  "invoiceNumber": "FA-2026-0192",
  "invoiceDate": "2026-11-28",
  "subtotalCents": "1250000",
  "vatCents": "0",
  "totalCents": "1250000",
  "currency": "DZD",
  "imageMime": "image/jpeg",
  "imageSha256": "<lowercase hex>",
  "imageBytes": 284512,
  "capturedAt": "2026-11-28T14:03:22.000Z",
  "imageBase64": "/9j/4AAQSkZJRgABAQ..."
}
```

Server steps:

1. Verify HMAC over the exact raw body; on failure return 403 with `ok=false`.
2. Parse JSON, require `clientUuid`, `deviceId`, `imageBase64`, `imageSha256`,
   `imageMime`, and a decodable image. Supplier/date/total fields may be empty or
   absent at upload time (OCR/review fills them later).
3. Enforce limits: maximum encoded body, maximum decoded bytes, only JPEG,
   valid image decode. Reject invalid base64, truncation, or SHA mismatch with
   400.
4. Look up `client_uuid`. If it already exists, return the existing row with
   `alreadyApplied = true` and do not write another file or row.
5. Write the decoded image atomically to a server-generated filename under the
   PC invoice folder (temporary file then rename), never to a client-supplied
   path.
6. Insert the staging row with `status = received`, `server_id = id`, device id,
   client uuid and the optional metadata exactly as received.
7. Enqueue OCR work asynchronously; respond without waiting for OCR.
8. Response (200):
   `{ "ok": true, "id": 123, "clientUuid": "...", "status": "received",
      "alreadyApplied": false }`
   For a retry, return the existing id/status with `alreadyApplied = true`.

Status codes: 403 bad HMAC, 400 malformed/oversized/invalid image, 500 retryable
server failure. Never log `imageBase64` or OCR text at normal log levels.

### 5.3 Read/status endpoint

`GET /api/supplier_invoices?deviceId=<id>&since=<ISO>` authenticated with the
same timestamped HMAC signature used by `/api/products` and `/api/occasions`.
It returns metadata only, no image bytes:

- `id`, `clientUuid`, `status`, `purchaseId`, `invoiceNumber`, `invoiceDate`,
  `supplierName`, `totalCents`, `lastError`, `updatedAt`.
- The phone uses it after upload to move its local rows from `uploaded` to
  `needs_review`/`approved`/`rejected` and to learn the final purchase id.
- `since` makes polling cheap; an empty `since` returns the recent window.

No endpoint is needed for the PC to download an image: the PC already stored it.
An optional `GET /api/supplier_invoices/{id}/image` can be added later for a
second PC, but is out of scope for v1.

### 5.4 Why not reuse `/api/sync`?

`/api/sync` is a batch of financial operations with per-op idempotency by
`(deviceId, opId)` and a transactional ledger apply. An invoice image is a much
larger payload with a different lifecycle (upload, OCR, review, reject) and must
not enter the sale/purchase ledger until a human approves it. Keeping it on a
dedicated endpoint avoids coupling sales outbox failures to image upload and
keeps the existing protocol stable.

### 5.5 Phone upload queue

Use a separate durable state in `supplier_invoices` rather than the sales
`sync_outbox`:

- `queued` rows are selected oldest-first, in small batches.
- Upload one invoice per request so a large image cannot block a sales batch.
- On network/5xx errors: keep `queued`, increment `attempt_count`, apply
  exponential backoff, retain the file.
- On 4xx permanent errors: mark `upload_rejected`, store the server message,
  keep the image for the operator to retry manually or delete.
- On success: set `server_id`, `status = uploaded`, `uploaded_at`; then let the
  status pull update the review state.

Reuse the existing connection settings (`serverUrl`, `syncKey`, `deviceId`) and
the same `QNetworkAccessManager` pattern already used by `AndroidBackend`.

### 5.6 Security and privacy notes

- There is no TLS in the current LAN protocol. Invoice images contain supplier
  prices and names; anyone on the same LAN can observe plain HTTP. For v1,
  document this as a LAN-only deployment risk and recommend a future TLS or
  VPN option. Do not pretend HMAC provides confidentiality.
- HMAC protects integrity/authenticity of the body, not secrecy.
- The server must validate image content, cap size, generate filenames, and
  delete temporary files on every failure path.
- The phone stores images in private app data; no `WRITE_EXTERNAL_STORAGE`.
- Do not include full OCR text or base64 in crash logs, analytics or error
  dialogs that leave the device.

---

## 6. End-to-end workflow

1. **Open.** The operator opens the new "Factures fournisseurs" entry from the
   invoices area (or a dedicated tab if the navigation is extended). The list
   shows local captures and their statuses.
2. **Capture.** Tap the camera button. The camera page requests permission if
   needed, shows the live preview and captures one photo.
3. **Preview.** The operator sees the captured image full-screen, can retake, or
   confirm. Optionally rotate/crop is deferred to a later polish pass; the JPEG
   orientation is already corrected.
4. **Metadata (advisory).** A short form pre-fills today's date and lets the
   operator type supplier name, invoice number and total if they know them.
   These fields are optional at capture time; they are hints for the PC, not
   accounting entries.
5. **Save locally.** The backend compresses, hashes and writes the JPEG into
   private app data, inserts a `supplier_invoices` row with a new `client_uuid`
   and `status = queued`, and returns. This works with no network.
6. **Upload.** The queue uploads when the PC is reachable (automatic after save
   or on the next `syncNow`). The row moves through `uploading` to `uploaded`.
   A network failure leaves it queued and visible; nothing is lost.
7. **PC receives.** The server verifies, stores the image, inserts the staging
   row, starts OCR in the background and returns the id. The desktop shows a
   badge/count of new supplier invoices.
8. **OCRed.** OCR fills `ocr_text`, `ocr_lines_json`, suggested supplier, date,
   number and totals, and sets `needs_review` (or `ocr_failed` with a reason).
9. **Manual review on PC.** The review screen shows the image beside editable
   fields and the raw OCR text. The operator:
   - selects or creates the supplier,
   - corrects invoice number/date/VAT/total,
   - matches lines to products or leaves them description-only,
   - chooses add-to-stock, paid amount and settlement method,
   - approves or rejects.
10. **Approve.** Approval calls `PurchaseService::recordPurchase` (with the
    required open cash session only when paid in cash), links `purchase_id`, and
    marks the capture `approved`. Failure keeps it in `needs_review` with the
    service error.
11. **Status back to phone.** The phone's next status pull shows `approved` with
    the final invoice number/purchase id, or `rejected` with the reason. The
    capture is then eligible for local cleanup per the retention policy.
12. **Reject.** Rejection writes a reason and no purchase. The image remains for
    audit or can be re-opened later; the phone shows `rejected`.

ASCII flow:

```
Phone camera -> preview -> compress/hash -> local row (queued)
      -> POST /api/supplier_invoices (base64 + HMAC)
PC -> verify -> store image -> staging row (received) -> OCR worker
      -> needs_review -> operator review -> PurchaseService::recordPurchase
      -> staging row approved + purchase_id
Phone -> GET /api/supplier_invoices?deviceId=... -> status/purchase id
```

---

## 7. Proposed implementation slices (after approval)

1. **Schema + storage layer:** migration 22, shared `supplier_invoices` table,
   repository, image path/hash helpers, fresh-install parity.
2. **Phone capture:** Qt Multimedia dependency, manifest permission, capture
   QML page, compression/storage method on `AndroidBackend`, local list page.
3. **Upload endpoint:** HMAC verification, JSON/base64 validation, idempotent
   insert, image write, tests.
4. **PC OCR worker:** engine abstraction, Tesseract backend, text normalisation
   and invoice parser with fixture tests.
5. **PC review UI:** queue badge, review dialog/page, supplier/product matching,
   approval through `PurchaseService`, rejection with reason.
6. **Status sync + hardening:** phone status pull, retries/backoff, duplicate
   warnings, size limits, cleanup, Arabic OCR tuning, end-to-end loopback test.

### 7.1 Test design

- Migration 22 on a fresh database and on a version-21 database; re-running is
  a no-op.
- Image pipeline: orientation, downscale, EXIF removal, target size, SHA-256,
  orphan cleanup on failure.
- Upload endpoint: valid upload, bad HMAC, missing/oversized/invalid base64,
  SHA mismatch, non-JPEG, duplicate `client_uuid` returns `alreadyApplied`.
- OCR parser: Arabic-Indic digits, decimal comma, French/Arabic labels,
  quantity × price lines, total vs VAT, low-confidence fallback.
- Review approval: purchase created with correct lines/stock/totals; unmatched
  line stays description-only; failure rolls back and keeps staging row; link
  is set exactly once.
- Phone queue: capture offline, retry on reconnect, permanent rejection, status
  pull transitions, image retained/deleted according to policy.
- UI loopback: capture -> upload -> review -> approve -> phone sees approved.

---

## 8. Risks and open decisions

| Topic | Risk | Proposed default |
|---|---|---|
| OCR engine packaging | Tesseract/trained data must ship on Windows and Linux | Bundle/installer task before Phase 5 code; keep engine replaceable |
| Arabic OCR accuracy | Handwritten/low-quality bills misread | Human review mandatory; raw text shown; allow manual line entry |
| Image size | Large photos slow sync or exceed body limits | 1600 px / quality 80 / 400 KB target / 2 MB cap; enforce on both ends |
| Storage growth | Images accumulate on phone/PC | Retention policy; thumbnails; explicit PC delete after review |
| Duplicate invoices | Same paper photographed twice | `client_uuid` idempotency + SHA warning + supplier/number/date warning |
| Supplier matching | OCR name differs from PC supplier name | Normalised match and future alias table; operator can always choose |
| Missing total/date metadata | Phone upload before OCR | Allow null on upload; require values only at PC approval |
| TLS | Images visible on plain LAN | Document as LAN-only; schedule TLS as a separate hardening item |
| Navigation | Five tabs already full | Start with an entry from the invoices area; revisit tab layout with owner |

---

## 9. Phase 5 gate

This document is design only. No application code, schema migration, QML page or
network endpoint has been written. Implementation waits for owner approval of
the decisions above, especially:

1. PC-side OCR (Option B) as the primary engine.
2. The new shared `supplier_invoices` staging table (separate from
   `purchases` and from `service_invoices`).
3. Base64-in-JSON upload to `/api/supplier_invoices` with HMAC, pending future
   multipart/streaming if volume justifies it.
4. Mandatory human review before any `purchases` row is created.

**Stopping at the Phase 5 gate. Awaiting approval.**
