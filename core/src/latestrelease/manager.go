package latestrelease

import (
	"context"
	"maps"
	"regexp"
	"strings"
	"sync/atomic"
	"time"

	"github.com/google/go-github/v59/github"
	log "github.com/schollz/logger"
)

var managerArchive = regexp.MustCompile(`^_core-sample-manager-([0-9]+\.[0-9]+\.[0-9]+)-(macos-arm64\.zip|macos-x86_64\.zip|windows-x64\.zip|linux-x86_64\.tar\.gz)$`)

// ManagerDownloads holds immutable snapshots so serving a page never waits on GitHub.
type ManagerDownloads struct {
	urls atomic.Value
}

func (m *ManagerDownloads) URLs() map[string]string {
	urls, _ := m.urls.Load().(map[string]string)
	return urls
}

func (m *ManagerDownloads) Run(ctx context.Context) {
	client := github.NewClient(nil)
	ticker := time.NewTicker(30 * time.Minute)
	defer ticker.Stop()
	for {
		requestCtx, cancel := context.WithTimeout(ctx, 15*time.Second)
		err := m.refresh(requestCtx, client)
		cancel()
		if err != nil {
			log.Errorf("refreshing sample manager downloads: %v", err)
		}
		select {
		case <-ctx.Done():
			return
		case <-ticker.C:
		}
	}
}

// Platforms are published independently, sometimes days after a firmware tag.
// Walk releases newest first and take the first complete archive for each build.
func (m *ManagerDownloads) refresh(ctx context.Context, client *github.Client) error {
	urls := make(map[string]string)
	opts := &github.ListOptions{PerPage: 20}
	for {
		releases, response, err := client.Repositories.ListReleases(ctx, "schollz", "_core", opts)
		if err != nil {
			return err
		}
		for _, release := range releases {
			if release.GetDraft() || release.GetPrerelease() {
				continue
			}
			for _, asset := range release.Assets {
				match := managerArchive.FindStringSubmatch(asset.GetName())
				if match == nil || release.GetTagName() != "v"+match[1] || asset.GetState() != "uploaded" || asset.GetSize() <= 0 {
					continue
				}
				build, _, _ := strings.Cut(match[2], ".")
				if urls[build] == "" {
					urls[build] = "https://github.com/schollz/_core/releases/download/" + release.GetTagName() + "/" + asset.GetName()
				}
			}
		}
		if len(urls) == 4 || response.NextPage == 0 {
			break
		}
		opts.Page = response.NextPage
	}

	previous := m.URLs()
	if previous != nil {
		merged := maps.Clone(previous)
		maps.Copy(merged, urls)
		urls = merged
	}
	m.urls.Store(urls)
	return nil
}
