package latestrelease

import (
	"context"
	"fmt"
	"net/http"
	"net/http/httptest"
	"net/url"
	"testing"

	"github.com/google/go-github/v59/github"
	"github.com/stretchr/testify/require"
)

func TestManagerDownloads(t *testing.T) {
	// A partially published version, followed by the last complete release.
	server := httptest.NewServer(http.HandlerFunc(func(w http.ResponseWriter, r *http.Request) {
		if r.URL.Query().Get("page") == "2" {
			fmt.Fprint(w, `[{"tag_name":"v1.2.3","assets":[
				{"name":"_core-sample-manager-1.2.3-macos-arm64.zip","state":"uploaded","size":42},
				{"name":"_core-sample-manager-1.2.3-macos-x86_64.zip","state":"uploaded","size":42},
				{"name":"_core-sample-manager-1.2.3-windows-x64.zip","state":"uploaded","size":42},
				{"name":"_core-sample-manager-1.2.3-linux-x86_64.tar.gz","state":"uploaded","size":42}
			]}]`)
			return
		}
		w.Header().Set("Link", `<http://`+r.Host+r.URL.Path+`?page=2>; rel="next"`)
		fmt.Fprint(w, `[
			{"tag_name":"v2.0.0","draft":true,"assets":[{"name":"_core-sample-manager-2.0.0-macos-arm64.zip","state":"uploaded","size":42}]},
			{"tag_name":"v1.3.0","prerelease":true,"assets":[{"name":"_core-sample-manager-1.3.0-macos-arm64.zip","state":"uploaded","size":42}]},
			{"tag_name":"v1.2.4","assets":[
				{"name":"_core-sample-manager-1.2.4-windows-x64.zip","state":"uploaded","size":42},
				{"name":"_core-sample-manager-1.2.4-macos-arm64.zip","state":"starter","size":42},
				{"name":"_core-sample-manager-1.2.4-macos-x86_64.zip","state":"uploaded","size":0},
				{"name":"_core-sample-manager-1.2.3-linux-x86_64.tar.gz","state":"uploaded","size":42},
				{"name":"_core-sample-manager-1.2.4-linux-x86_64-manifest.json","state":"uploaded","size":42}
			]}
		]`)
	}))
	defer server.Close()
	client := github.NewClient(server.Client())
	client.BaseURL, _ = url.Parse(server.URL + "/")
	var downloads ManagerDownloads
	require.Empty(t, downloads.URLs())
	require.NoError(t, downloads.refresh(context.Background(), client))
	const base = "https://github.com/schollz/_core/releases/download/"
	want := map[string]string{
		"macos-arm64":  base + "v1.2.3/_core-sample-manager-1.2.3-macos-arm64.zip",
		"macos-x86_64": base + "v1.2.3/_core-sample-manager-1.2.3-macos-x86_64.zip",
		"linux-x86_64": base + "v1.2.3/_core-sample-manager-1.2.3-linux-x86_64.tar.gz",
		"windows-x64":  base + "v1.2.4/_core-sample-manager-1.2.4-windows-x64.zip",
	}
	require.Equal(t, want, downloads.URLs())
	server.Close()
	require.Error(t, downloads.refresh(context.Background(), client))
	require.Equal(t, want, downloads.URLs())
}
