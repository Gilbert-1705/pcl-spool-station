// Command spool-station is the Prusa Connect Local module of PCL Spool
// Station. It serves the station's device API and the page's API under
// /api/v1/modules/<namespace>/ and calls the Materials extension for spools,
// materials and printer tools.
package main

import (
	"context"
	_ "embed"
	"errors"
	"fmt"
	"maps"
	"os"
	"os/signal"
	"syscall"
	"time"

	"github.com/prusa3d/prusa-connect/sdk/extension"
	"github.com/prusa3d/prusa-connect/sdk/routesapi"
	"github.com/prusa3d/prusa-connect/sdk/stateapi"
	"github.com/prusa3d/prusa-connect/sdk/wire"
	"github.com/prusa3d/prusa-connect/sdk/wirerpc"

	"github.com/gilbert-1705/pcl-spool-station/internal/materials"
	"github.com/gilbert-1705/pcl-spool-station/internal/station"
)

const (
	name    = "spool-station"
	release = extension.Version("0.2.2")
)

//go:embed openapi.json
var openapi []byte

func main() {
	if err := run(); err != nil {
		fmt.Fprintf(os.Stderr, "%s: %v\n", name, err)
		os.Exit(1)
	}
}

// run writes the handshake line on standard output and serves the host's
// calls until it closes the channel. Standard error is this process's log.
func run() error {
	ctx, stop := signal.NotifyContext(context.Background(), os.Interrupt, syscall.SIGTERM)
	defer stop()

	line, err := wire.Handshake{
		Protocol: wire.ProtocolMajor,
		MinMinor: wire.MinMinor,
		MaxMinor: wire.MaxMinor,
		Address:  wire.StdioAddress,
	}.Line()
	if err != nil {
		return err
	}

	if _, err = os.Stdout.WriteString(line); err != nil {
		return err
	}

	serves := wirerpc.Methods{}

	conn, err := wirerpc.NewConn(stdio{}, wirerpc.Options{Role: wirerpc.RoleChild, Methods: serves})
	if err != nil {
		return err
	}

	svc := station.New(
		materials.New(routesapi.NewClient(conn)),
		records{stateapi.NewClient(conn)},
		time.Now,
	)

	maps.Copy(serves, wirerpc.Methods{
		wirerpc.MethodInfo: func(context.Context, wirerpc.Call) (any, error) {
			return routesapi.Describe(wirerpc.Info{
				Name:     name,
				Version:  release,
				Contract: wirerpc.Contract,
				Serves:   []wirerpc.Method{wirerpc.MethodConfigure},
			}, openapi)
		},
		wirerpc.MethodConfigure: wirerpc.ConfigureGranted(func(_ context.Context, held station.Settings, grants wirerpc.Grants) error {
			for _, w := range held.EmptyWeights {
				if w.Grams <= 0 || w.Grams >= 2000 || w.Label == "" {
					return fmt.Errorf("empty_weights: %q with %v g is not a spool weight", w.Label, w.Grams)
				}
			}

			if _, err := station.ParseFirmwareKey(held.FirmwarePublicKey); err != nil {
				return err
			}

			svc.Configure(held)
			svc.SetDataDir(grants.Data)

			return nil
		}),
		wirerpc.MethodShutdown: func(context.Context, wirerpc.Call) (any, error) { return nil, nil },
		routesapi.MethodServe:  routesapi.Serve(svc.Handler()),
	})

	return conn.Serve(ctx)
}

// records adapts the host's record store to station.Store.
type records struct {
	r stateapi.Records
}

func (s records) Get(ctx context.Context, key string) ([]byte, error) {
	v, err := s.r.Get(ctx, stateapi.Key(key))
	if errors.Is(err, stateapi.ErrNoRecord) {
		return nil, station.ErrNoRecord
	}

	return v.Bytes, err
}

func (s records) Put(ctx context.Context, key string, value []byte) error {
	_, err := s.r.Put(ctx, stateapi.Key(key), value)

	return err
}

func (s records) Delete(ctx context.Context, key string) error {
	err := s.r.Delete(ctx, stateapi.Key(key))
	if errors.Is(err, stateapi.ErrNoRecord) {
		return nil
	}

	return err
}

func (s records) List(ctx context.Context, prefix string) ([]string, error) {
	keys, err := s.r.List(ctx, stateapi.Key(prefix))
	if err != nil {
		return nil, err
	}

	out := make([]string, len(keys))
	for i, k := range keys {
		out[i] = string(k)
	}

	return out, nil
}

// stdio is the channel the host handed this process.
type stdio struct{}

func (stdio) Read(p []byte) (int, error)  { return os.Stdin.Read(p) }
func (stdio) Write(p []byte) (int, error) { return os.Stdout.Write(p) }
func (stdio) Close() error                { return os.Stdin.Close() }
