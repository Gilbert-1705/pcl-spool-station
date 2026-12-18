// Package materials calls the routes of the Prusa Connect Materials extension
// through the host (routes.call), as the person whose request is being
// served. It covers the few routes the station needs and nothing else.
package materials

import (
	"context"
	"encoding/json"
	"errors"
	"fmt"
	"net/http"
	"net/url"
	"strconv"

	"github.com/prusa3d/prusa-connect/sdk/routesapi"
)

// Namespace is where the Materials extension mounts its routes.
const Namespace = "com.github.aux.prusa3d.materials"

// Caller makes one call to another module. *routesapi.Client is one.
type Caller interface {
	Call(ctx context.Context, params routesapi.CallParams) (routesapi.Response, error)
}

// Errors the client returns. A refusal by Materials is a *Refusal.
var (
	// ErrNoPrincipal is returned when a call names no person.
	ErrNoPrincipal = errors.New("materials: no person behind the request")

	ErrUnavailable = errors.New("materials: the Materials extension is not installed or not running")
	ErrNotFound    = errors.New("materials: not found")
)

// Refusal is a problem+json answer from Materials.
type Refusal struct {
	Status int    `json:"status"`
	Code   string `json:"code"`
	Title  string `json:"title"`
	Detail string `json:"detail"`
	// Params are the refusal's own facts, such as "reason" and "state" of a
	// tool Materials will not change.
	Params map[string]any `json:"params"`
}

// Param reads one text parameter of the refusal, "" when there is none.
func (r *Refusal) Param(name string) string {
	s, _ := r.Params[name].(string)

	return s
}

// ToolRefused is the code Materials answers a tool change its rules refuse
// with; the reason is in the parameter "reason".
const ToolRefused = "materials/TOOL_REFUSED"

func (r *Refusal) Error() string {
	if r.Detail != "" {
		return fmt.Sprintf("materials: %s (%s): %s", r.Title, r.Code, r.Detail)
	}

	return fmt.Sprintf("materials: %s (%s, HTTP %d)", r.Title, r.Code, r.Status)
}

// Client is the typed view of the Materials routes.
type Client struct {
	caller Caller
}

// New wraps a caller.
func New(caller Caller) *Client { return &Client{caller: caller} }

func (c *Client) do(ctx context.Context, principal, method, path string, query url.Values, in, out any) error {
	// Every call runs as the person of the open request. Without one the
	// call would run as this module, with the module's own grants: refused.
	if principal == "" {
		return ErrNoPrincipal
	}

	params := routesapi.CallParams{
		Module:    Namespace,
		Principal: principal,
		Method:    method,
		Path:      path,
		Query:     query.Encode(),
		Headers:   map[string][]string{"Accept": {"application/json"}},
	}

	if in != nil {
		body, err := json.Marshal(in)
		if err != nil {
			return err
		}

		params.Body = body
		params.Headers["Content-Type"] = []string{"application/json"}
	}

	resp, err := c.caller.Call(ctx, params)
	if err != nil {
		if errors.Is(err, routesapi.ErrCallUnavailable) || errors.Is(err, routesapi.ErrCallNotDeclared) {
			return fmt.Errorf("%w: %v", ErrUnavailable, err)
		}

		return err
	}

	if resp.Status >= 300 {
		if resp.Status == http.StatusNotFound {
			return fmt.Errorf("%w: %s %s", ErrNotFound, method, path)
		}

		refusal := &Refusal{Status: resp.Status}
		if json.Unmarshal(resp.Body, refusal) != nil || refusal.Title == "" {
			refusal.Title = http.StatusText(resp.Status)
		}

		return refusal
	}

	if out == nil || len(resp.Body) == 0 {
		return nil
	}

	if err := json.Unmarshal(resp.Body, out); err != nil {
		return fmt.Errorf("materials: %s %s answered unreadable JSON: %w", method, path, err)
	}

	return nil
}

// ToolRef says which printer tool a spool sits in.
type ToolRef struct {
	DeviceID string `json:"device_id"`
	ToolID   string `json:"tool_id"`
	Gone     bool   `json:"gone"`
}

// Spool is a spool as Materials keeps it. full_weight_g is filament plus empty
// spool; remaining_weight_g is filament alone.
type Spool struct {
	ID               int64    `json:"id"`
	UUID             string   `json:"uuid"`
	MaterialUUID     string   `json:"material_uuid"`
	MaterialName     string   `json:"material_name"`
	BrandName        string   `json:"brand_name"`
	Class            string   `json:"class"`
	Type             string   `json:"type"`
	ColorRGBA        string   `json:"color_rgba"`
	Density          float64  `json:"density"`
	DiameterUM       int      `json:"diameter_um"`
	PackageUUID      string   `json:"package_uuid"`
	FullWeightG      float64  `json:"full_weight_g"`
	EmptyWeightG     float64  `json:"empty_weight_g"`
	RemainingWeightG float64  `json:"remaining_weight_g"`
	LocationID       int64    `json:"location_id"`
	Location         string   `json:"location"`
	Notes            string   `json:"notes"`
	ArchivedAt       *string  `json:"archived_at"`
	Tool             *ToolRef `json:"tool"`
}

// SpoolPage is one page of GET /spools.
type SpoolPage struct {
	Spools []Spool `json:"spools"`
	Total  int     `json:"total"`
	Next   *int    `json:"next"`
}

// Spools reads one page of spools, of one material when material is set.
func (c *Client) Spools(ctx context.Context, principal, material string, offset, limit int) (SpoolPage, error) {
	q := url.Values{}
	if material != "" {
		q.Set("material", material)
	}

	q.Set("offset", strconv.Itoa(offset))
	q.Set("limit", strconv.Itoa(limit))

	var page SpoolPage

	err := c.do(ctx, principal, http.MethodGet, "/spools", q, nil, &page)

	return page, err
}

// FindSpool walks the spool list for a spool by id or uuid. Materials has no
// route for one spool, so this pages through the stock. match decides.
func (c *Client) FindSpool(ctx context.Context, principal string, match func(Spool) bool) (Spool, error) {
	offset := 0

	for range 200 { // at most 200 pages of 100
		page, err := c.Spools(ctx, principal, "", offset, 100)
		if err != nil {
			return Spool{}, err
		}

		for _, s := range page.Spools {
			if match(s) {
				return s, nil
			}
		}

		if page.Next == nil || *page.Next <= offset {
			break
		}

		offset = *page.Next
	}

	return Spool{}, ErrNotFound
}

// SpoolPatch is the body of PATCH /spools/{id}. Nil fields are left alone.
type SpoolPatch struct {
	RemainingWeightG *float64 `json:"remaining_weight_g,omitempty"`
	Notes            *string  `json:"notes,omitempty"`
	LocationID       *int64   `json:"location_id,omitempty"`
	Archived         *bool    `json:"archived,omitempty"`
}

// PatchSpool changes a spool and answers it.
func (c *Client) PatchSpool(ctx context.Context, principal string, id int64, patch SpoolPatch) (Spool, error) {
	var s Spool

	err := c.do(ctx, principal, http.MethodPatch, "/spools/"+strconv.FormatInt(id, 10), nil, patch, &s)

	return s, err
}

// SpoolDraft is the body of POST /spools.
type SpoolDraft struct {
	MaterialUUID     string  `json:"material_uuid"`
	PackageUUID      string  `json:"package_uuid,omitempty"`
	FullWeightG      float64 `json:"full_weight_g,omitempty"`
	EmptyWeightG     float64 `json:"empty_weight_g,omitempty"`
	RemainingWeightG float64 `json:"remaining_weight_g"`
	Notes            string  `json:"notes,omitempty"`
	Quantity         int     `json:"quantity"`
	LocationID       int64   `json:"location_id,omitempty"`
}

// AddSpools makes spools and answers their ids.
func (c *Client) AddSpools(ctx context.Context, principal string, draft SpoolDraft) ([]int64, error) {
	if draft.Quantity == 0 {
		draft.Quantity = 1
	}

	var added struct {
		IDs []int64 `json:"ids"`
	}

	err := c.do(ctx, principal, http.MethodPost, "/spools", nil, draft, &added)

	return added.IDs, err
}

// Row is one material of GET /materials.
type Row struct {
	UUID       string  `json:"uuid"`
	Name       string  `json:"name"`
	BrandName  string  `json:"brand_name"`
	Class      string  `json:"class"`
	Type       string  `json:"type"`
	ColorRGBA  string  `json:"color_rgba"`
	Spools     int     `json:"spools"`
	RemainingG float64 `json:"remaining_g"`
}

// MaterialPage is one page of GET /materials.
type MaterialPage struct {
	Rows  []Row `json:"rows"`
	Total int   `json:"total"`
	Next  *int  `json:"next"`
}

// MaterialQuery narrows GET /materials.
type MaterialQuery struct {
	Q       string
	InStock bool
	Offset  int
	Limit   int
}

// Materials reads one page of materials.
func (c *Client) Materials(ctx context.Context, principal string, mq MaterialQuery) (MaterialPage, error) {
	q := url.Values{}
	if mq.Q != "" {
		q.Set("q", mq.Q)
	}

	if mq.InStock {
		q.Set("in_stock", "true")
	}

	q.Set("offset", strconv.Itoa(mq.Offset))
	q.Set("limit", strconv.Itoa(mq.Limit))

	var page MaterialPage

	err := c.do(ctx, principal, http.MethodGet, "/materials", q, nil, &page)

	return page, err
}

// MaterialFields are the properties of a catalogue or custom material.
type MaterialFields struct {
	UUID         string   `json:"uuid"`
	Name         string   `json:"name"`
	BrandName    string   `json:"brand_name"`
	Class        string   `json:"class"`
	Type         string   `json:"type"`
	Abbreviation string   `json:"abbreviation"`
	ColorRGBA    string   `json:"color_rgba"`
	Density      float64  `json:"density"`
	DiameterUM   int      `json:"diameter_um"`
	TD           float64  `json:"transmission_distance"`
	MinPrint     int      `json:"min_print_temp"`
	MaxPrint     int      `json:"max_print_temp"`
	Preheat      int      `json:"preheat_temp"`
	MinBed       int      `json:"min_bed_temp"`
	MaxBed       int      `json:"max_bed_temp"`
	Chamber      int      `json:"chamber_temp"`
	MinChamber   int      `json:"min_chamber_temp"`
	MaxChamber   int      `json:"max_chamber_temp"`
	DryingTemp   int      `json:"drying_temp"`
	DryingTime   int      `json:"drying_time_min"`
	Tags         []string `json:"tags"`
}

// Package is one package (product) of a material.
type Package struct {
	UUID          string  `json:"uuid"`
	GTIN          string  `json:"gtin"`
	NetWeightG    float64 `json:"net_weight_g"`
	EmptyWeightG  float64 `json:"empty_weight_g"`
	ContainerName string  `json:"container_name"`
}

// Detail is GET /materials/{uuid}: the row, the material from the catalogue
// or a custom one, and its packages.
type Detail struct {
	Row
	Material *MaterialFields `json:"material"`
	Custom   *MaterialFields `json:"custom"`
	Packages []Package       `json:"packages"`
}

// Fields returns the catalogue or the custom material, whichever is set.
func (d Detail) Fields() MaterialFields {
	switch {
	case d.Material != nil:
		return *d.Material
	case d.Custom != nil:
		return *d.Custom
	default:
		return MaterialFields{UUID: d.UUID, Name: d.Name, BrandName: d.BrandName, Class: d.Class, Type: d.Type, ColorRGBA: d.ColorRGBA}
	}
}

// Material reads one material.
func (c *Client) Material(ctx context.Context, principal, uuid string) (Detail, error) {
	var d Detail

	err := c.do(ctx, principal, http.MethodGet, "/materials/"+url.PathEscape(uuid), nil, nil, &d)

	return d, err
}

// Printer is one printer Materials knows.
type Printer struct {
	ID         string `json:"id"`
	Name       string `json:"name"`
	Model      string `json:"model"`
	Connected  bool   `json:"connected"`
	State      string `json:"state"`
	MayOperate bool   `json:"may_operate"`
}

// Assignment is what a tool holds.
type Assignment struct {
	MaterialUUID string `json:"material_uuid"`
	MaterialName string `json:"material_name"`
	BrandName    string `json:"brand_name"`
	ColorRGBA    string `json:"color_rgba"`
	SpoolID      *int64 `json:"spool_id"`
}

// Tool is one tool of a printer: a head, or a slot of a multi-material unit.
type Tool struct {
	ID         string      `json:"id"`
	Kind       string      `json:"kind"`
	Active     bool        `json:"active"`
	Assignment *Assignment `json:"assignment"`
	Assign     string      `json:"assign"`
	// Reported is what the printer reports loaded on the tool, nil when it
	// reports nothing.
	Reported *Reported `json:"reported"`
}

// Reported is the material a printer reports on a tool. Abbreviation is
// empty for a tool reported empty.
type Reported struct {
	Abbreviation string `json:"abbreviation"`
	Type         string `json:"type"`
}

// PrinterTools is GET /printers/{device}/tools.
type PrinterTools struct {
	Printer
	Tools []Tool `json:"tools"`
}

// Printers reads the printers.
func (c *Client) Printers(ctx context.Context, principal string) ([]Printer, error) {
	var out struct {
		Printers []Printer `json:"printers"`
	}

	q := url.Values{}
	q.Set("limit", "50")

	err := c.do(ctx, principal, http.MethodGet, "/printers", q, nil, &out)

	return out.Printers, err
}

// Tools reads a printer and its tools.
func (c *Client) Tools(ctx context.Context, principal, device string) (PrinterTools, error) {
	var out PrinterTools

	err := c.do(ctx, principal, http.MethodGet, "/printers/"+url.PathEscape(device)+"/tools", nil, nil, &out)

	return out, err
}

// Assign puts a spool into a printer tool.
func (c *Client) Assign(ctx context.Context, principal, device, tool string, spool int64) error {
	body := map[string]any{"spool_id": spool}

	return c.do(ctx, principal, http.MethodPut,
		"/printers/"+url.PathEscape(device)+"/tools/"+url.PathEscape(tool), nil, body, nil)
}

// Unassign empties a printer tool.
func (c *Client) Unassign(ctx context.Context, principal, device, tool string) error {
	return c.do(ctx, principal, http.MethodDelete,
		"/printers/"+url.PathEscape(device)+"/tools/"+url.PathEscape(tool), nil, nil, nil)
}
