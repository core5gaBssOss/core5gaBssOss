{{/*
The NF's config: the generated files/mbstf.json with values `configOverrides` merged over it
(ADR-0513). Rendered into the ConfigMap; its checksum restarts the pod when it changes.
*/}}
{{- define "mbstf.config" -}}
{{- mustMergeOverwrite (.Files.Get "files/mbstf.json" | fromJson) (deepCopy .Values.configOverrides) | toPrettyJson -}}
{{- end -}}
