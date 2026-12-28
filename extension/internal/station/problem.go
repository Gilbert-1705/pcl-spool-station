package station

import (
	"encoding/json"
	"errors"
	"io"
	"mime"
	"net/http"

	"github.com/gilbert-1705/pcl-spool-station/internal/materials"
)

// The codes the station maps to its own texts. They are part of the device
// API and do not change meaning.
const (
	CodeBadRequest          = "station/BAD_REQUEST"
	CodeUnknownSpool        = "station/UNKNOWN_SPOOL"
	CodeEmptyWeightUnknown  = "station/EMPTY_WEIGHT_UNKNOWN"
	CodeTagTooSmall         = "station/TAG_TOO_SMALL"
	CodeTagVerifyFailed     = "station/TAG_VERIFY_FAILED"
	CodePlanExpired         = "station/PLAN_EXPIRED"
	CodeMaterialsUnavailble = "station/MATERIALS_UNAVAILABLE"
	CodeMaterialsRefused    = "station/MATERIALS_REFUSED"
	CodeUnknownStation      = "station/UNKNOWN_STATION"
	CodeUnknownAsset        = "station/UNKNOWN_ASSET"
	CodeBadFile             = "station/BAD_FILE"
	CodePairingRequired     = "station/PAIRING_REQUIRED"
	CodeKeyRefused          = "station/KEY_REFUSED"
	CodeAlreadyPaired       = "station/ALREADY_PAIRED"
	CodeNoPairing           = "station/NO_PAIRING"
	CodeWrongPairingCode    = "station/WRONG_PAIRING_CODE"
	CodeNotYourPairing      = "station/NOT_YOUR_PAIRING"
	CodeNoPerson            = "station/NO_PERSON"
	CodeTooManyStations     = "station/TOO_MANY_STATIONS"
	CodePairingLocked       = "station/PAIRING_LOCKED"
	CodeStoreUnavailable    = "station/STORE_UNAVAILABLE"
	CodeTooManyEmpty        = "station/TOO_MANY_EMPTY_WEIGHTS"
	CodeUnknownEmpty        = "station/UNKNOWN_EMPTY_WEIGHT"
	CodeFirmwareUnavailable = "station/FIRMWARE_UNAVAILABLE"
	CodeFirmwareKeyMissing  = "station/FIRMWARE_KEY_MISSING"
	CodeBadFirmware         = "station/BAD_FIRMWARE"
	CodeNoFirmwareOffer     = "station/NO_FIRMWARE_OFFER"
	// The reasons Materials refuses to change a tool, one code each so the
	// station can say what to do. TOOL_LOADED carries the reported material
	// in detail, TOOL_BUSY the printer's state.
	CodeToolPrinting = "station/TOOL_PRINTING"
	CodeToolBusy     = "station/TOOL_BUSY"
	CodeToolLoaded   = "station/TOOL_LOADED"
	CodeToolEmpty    = "station/TOOL_EMPTY"
	CodeToolFromNFC  = "station/TOOL_FROM_NFC"
)

// toolCodes maps the reasons of Materials' tool rules (PCL 0.1.0-beta.3,
// extensions/materials/internal/assign) to the station's codes. A reason not
// listed stays a MATERIALS_REFUSED.
//
//nolint:gochecknoglobals // a closed table read at run time, never written.
var toolCodes = map[string]struct{ code, title string }{
	"printing":        {CodeToolPrinting, "The printer is printing"},
	"busy":            {CodeToolBusy, "The printer is busy"},
	"reported-loaded": {CodeToolLoaded, "The printer reports another material loaded"},
	"reported-empty":  {CodeToolEmpty, "The printer reports no filament loaded"},
	"nfc":             {CodeToolFromNFC, "The printer read this spool off its NFC tag"},
}

// Problem is an RFC 9457 problem+json body.
type Problem struct {
	Type   string         `json:"type"`
	Status int            `json:"status"`
	Code   string         `json:"code"`
	Title  string         `json:"title"`
	Detail string         `json:"detail,omitempty"`
	Params map[string]any `json:"params,omitempty"`
}

func problem(w http.ResponseWriter, status int, code, title, detail string, params map[string]any) {
	w.Header().Set("Content-Type", "application/problem+json")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(Problem{
		Type: "about:blank", Status: status, Code: code, Title: title, Detail: detail, Params: params,
	})
}

func badRequest(w http.ResponseWriter, detail string) {
	problem(w, http.StatusBadRequest, CodeBadRequest, "The request is not one the station API accepts", detail, nil)
}

// storeFailed answers a failed read or write of the module's records. The
// host's error stays out of the answer: it names wire details that help no
// one who asked.
func storeFailed(w http.ResponseWriter, title string) {
	problem(w, http.StatusServiceUnavailable, CodeStoreUnavailable, title,
		"The record store of Prusa Connect Local did not answer. Is a record backend declared under resources.db?", nil)
}

// fromMaterials answers an error a Materials call returned.
func fromMaterials(w http.ResponseWriter, err error) {
	var refusal *materials.Refusal

	switch {
	case errors.Is(err, materials.ErrNoPrincipal):
		problem(w, http.StatusForbidden, CodeNoPerson, "No person behind the request", "", nil)
	case errors.Is(err, materials.ErrUnavailable):
		problem(w, http.StatusServiceUnavailable, CodeMaterialsUnavailble,
			"The Materials extension is not installed or not running", err.Error(), nil)
	case errors.Is(err, materials.ErrNotFound):
		problem(w, http.StatusNotFound, CodeUnknownSpool, "Not found in Materials", err.Error(), nil)
	case errors.As(err, &refusal):
		problem(w, http.StatusBadGateway, CodeMaterialsRefused, "Materials refused the change", refusal.Title,
			map[string]any{"status": refusal.Status, "code": refusal.Code})
	default:
		problem(w, http.StatusBadGateway, CodeMaterialsRefused, "Materials could not be reached", err.Error(), nil)
	}
}

func answer(w http.ResponseWriter, status int, body any) {
	w.Header().Set("Content-Type", "application/json")
	w.WriteHeader(status)
	_ = json.NewEncoder(w).Encode(body)
}

// jsonBody refuses a body that is not declared as JSON with 415. A plain
// form or text a page of another site can send without a preflight is
// therefore never read.
func jsonBody(w http.ResponseWriter, r *http.Request) bool {
	media, _, err := mime.ParseMediaType(r.Header.Get("Content-Type"))
	if err != nil || media != "application/json" {
		problem(w, http.StatusUnsupportedMediaType, CodeBadRequest, "The body must be JSON",
			"Content-Type must be application/json", nil)

		return false
	}

	return true
}

// decode reads a JSON body into v. Unknown fields are ignored, so a newer
// firmware can talk to an older module. It answers the error itself and
// returns false.
func decode(w http.ResponseWriter, r *http.Request, v any) bool {
	if !jsonBody(w, r) {
		return false
	}

	dec := json.NewDecoder(io.LimitReader(r.Body, 1<<20))

	if err := dec.Decode(v); err != nil {
		badRequest(w, err.Error())

		return false
	}

	return true
}
